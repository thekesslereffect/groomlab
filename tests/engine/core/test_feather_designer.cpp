// SPDX-License-Identifier: Apache-2.0
// The Feather Designer's canvas model (feather_designer.h, issue 178): hits, edits, the preview
// of a design and a shape traced from its barbs.

#include <gtest/gtest.h>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>

#include <nlohmann/json.hpp>

#include "groomlab/feather_designer.h"
#include "groomlab/feather_designs.h"
#include "groomlab/graph.h"
#include "groomlab/presets.h"

namespace groomlab {
namespace {

using nlohmann::json;

// A design's Compound params from a shipped feathers_<name> preset (its first Compound).
std::string presetDesign(const std::string& name) {
    std::ifstream in(std::filesystem::u8path(presetPath("feathers_" + name, {GROOMLAB_SHIPPED_PRESETS})));
    std::stringstream text;
    text << in.rdbuf();
    const json graph = json::parse(presetGraphJson(text.str(), std::nullopt));
    for (const json& n : graph["nodes"]) {
        if (n.value("type", std::string()) == "Compound") return n["params"].dump();
    }
    return {};
}

TEST(FeatherDesigner, HitsHandlesBeforeCurves) {
    FeatherShape shape = starterFeatherShape();  // the right side drawn, the left mirroring it
    ASSERT_TRUE(featherShapeMirrored(shape));
    FeatherHit hit = featherShapeHit(shape, {0.35f, 0.27f}, 0.02f);
    EXPECT_EQ(hit.part, FeatherPart::outlinePoint);
    EXPECT_EQ(hit.side, 1);
    EXPECT_EQ(hit.index, 1);
    // The mirrored image's handle edits the drawn side's point.
    hit = featherShapeHit(shape, {0.35f, -0.27f}, 0.02f);
    EXPECT_EQ(hit.part, FeatherPart::outlinePoint);
    EXPECT_EQ(hit.side, 1);
    moveFeatherOutlinePoint(shape, hit.side, hit.index, {0.4f, -0.3f});
    EXPECT_EQ(shape.right[1], (FeatherPoint{0.4f, 0.3f}));
    // Between handles: the curve, its share along the outline; nothing far off.
    hit = featherShapeHit(shape, {0.6f, -0.29f}, 0.03f);
    EXPECT_EQ(hit.part, FeatherPart::outlineSpan);
    EXPECT_EQ(hit.side, -1);
    EXPECT_GT(hit.share, 0.3f);
    EXPECT_LT(hit.share, 0.8f);
    EXPECT_EQ(featherShapeHit(shape, {0.6f, 0.05f}, 0.02f).part, FeatherPart::none);
    // A handle added on the mirrored side goes into the drawn side, between the right two.
    EXPECT_EQ(addFeatherOutlinePoint(shape, -1, {0.6f, -0.29f}), 2);
    EXPECT_EQ(shape.right.size(), 5u);
    EXPECT_TRUE(shape.left.empty());
    EXPECT_TRUE(removeFeatherOutlinePoint(shape, 1, 2));
    EXPECT_TRUE(removeFeatherOutlinePoint(shape, 1, 1));
    EXPECT_FALSE(removeFeatherOutlinePoint(shape, 1, 1)) << "3 handles stay";
}

TEST(FeatherDesigner, MirrorFlowNotchesAndDown) {
    FeatherShape shape = starterFeatherShape();
    setFeatherShapeMirrored(shape, false);
    EXPECT_EQ(shape.left, shape.right) << "the left drawn from a copy of the right";
    moveFeatherOutlinePoint(shape, -1, 1, {0.3f, -0.1f});
    EXPECT_NE(shape.left, shape.right);
    setFeatherShapeMirrored(shape, true);
    EXPECT_TRUE(shape.left.empty());

    // A stroke out from near the shaft: a flow line on its end's side, starting on the shaft.
    EXPECT_EQ(addFeatherFlowLine(shape, {{0.5f, -0.01f}}), -1);
    EXPECT_EQ(addFeatherFlowLine(shape, {{0.5f, -0.01f}, {0.5005f, -0.012f}}), -1) << "a click";
    std::vector<CanvasPoint> stroke;
    for (int i = 0; i <= 20; ++i) stroke.push_back({0.5f + 0.01f * static_cast<float>(i), -0.01f - 0.012f * static_cast<float>(i)});
    ASSERT_EQ(addFeatherFlowLine(shape, stroke), 0);
    const FeatherFlow& line = shape.flow[0];
    EXPECT_EQ(line.side, -1);
    EXPECT_EQ(line.points.size(), 4u);
    EXPECT_EQ(line.points.front()[1], 0.0f);
    EXPECT_NEAR(line.points.back()[1], 0.25f, 1e-4f);
    FeatherHit hit = featherShapeHit(shape, {0.7f, -0.25f}, 0.02f);
    EXPECT_EQ(hit.part, FeatherPart::flowPoint);
    EXPECT_EQ(hit.index, 0);
    EXPECT_EQ(hit.point, 3);
    moveFeatherFlowPoint(shape, 0, 0, {0.45f, -0.2f});
    EXPECT_EQ(shape.flow[0].points[0], (FeatherPoint{0.45f, 0.0f})) << "its root stays on the shaft";

    // A notch on the outline where it was clicked, dragged along it.
    ASSERT_EQ(addFeatherNotch(shape, 1, 0.5f), 0);
    const FeatherPoint at = FeatherOutline(shape.right).pointAt(0.5f);
    hit = featherShapeHit(shape, {at[0], at[1]}, 0.02f);
    EXPECT_EQ(hit.part, FeatherPart::notch);
    EXPECT_NEAR(featherOutlineShare(shape, 1, {at[0], at[1] + 0.01f}), 0.5f, 0.03f) << "a notch dragged there stays put";
    moveFeatherNotch(shape, 0, 1.5f);
    EXPECT_EQ(shape.notches[0].at, 1.0f);
    setFeatherNotchWidth(shape, 0, 0.1f);
    EXPECT_EQ(shape.notches[0].width, 0.1f);
    removeFeatherNotch(shape, 0);
    EXPECT_TRUE(shape.notches.empty());

    setFeatherDown(shape, 0.3f);
    hit = featherShapeHit(shape, {0.305f, 0.1f}, 0.02f);
    EXPECT_EQ(hit.part, FeatherPart::down);
    setFeatherDown(shape, 3.0f);
    EXPECT_EQ(shape.down, 1.0f);
    removeFeatherFlowLine(shape, 0);
    EXPECT_TRUE(shape.flow.empty());
    // A shape edited here reads back from its text as it is (6 decimals).
    EXPECT_EQ(featherShapeToJson(featherShapeFromJson(featherShapeToJson(shape))), featherShapeToJson(shape));
}

TEST(FeatherDesigner, PreviewGrowsTheDesignOnTheCanvas) {
    const std::string contour = presetDesign("contour");
    ASSERT_FALSE(contour.empty());
    const FeatherPreview plain = featherDesignPreview(contour);
    ASSERT_EQ(plain.error, "");
    ASSERT_GT(plain.lines.size(), 10u);
    ASSERT_EQ(plain.kinds.size(), plain.lines.size());
    int shafts = 0, left = 0, right = 0;
    for (std::size_t i = 0; i < plain.lines.size(); ++i) {
        if (plain.kinds[i] == FeatherPreview::shaft) {
            ++shafts;
            EXPECT_NEAR(plain.lines[i].front()[0], 0.0f, 1e-4f);
            EXPECT_NEAR(plain.lines[i].back()[0], 1.0f, 0.02f) << "the shaft from along 0 to 1";
            continue;
        }
        (plain.lines[i].back()[1] < 0.0f ? left : right) += 1;
    }
    EXPECT_LE(shafts, 1);
    EXPECT_GT(left, 0);
    EXPECT_GT(right, 0);

    // A drawn shape in place of the design's own: every vane barb's tip on the outline.
    const FeatherShape shape = starterFeatherShape();
    const FeatherPreview drawn = featherDesignPreview(contour, featherShapeToJson(shape));
    ASSERT_EQ(drawn.error, "");
    const FeatherOutline outline(shape.right);
    int onIt = 0;
    for (std::size_t i = 0; i < drawn.lines.size(); ++i) {
        if (drawn.kinds[i] != FeatherPreview::barb) continue;
        const CanvasPoint tip = drawn.lines[i].back();
        float best = 1e9f;
        for (const FeatherPoint& p : outline.curve()) best = std::min(best, std::hypot(p[0] - tip[0], p[1] - std::abs(tip[1])));
        onIt += best < 0.03f ? 1 : 0;
    }
    EXPECT_GT(onIt, 10);
    // The same drawing at another shaft length: the same feather on the canvas.
    const FeatherPreview longer = featherDesignPreview(contour, featherShapeToJson(shape), 3.0f);
    ASSERT_EQ(longer.lines.size(), drawn.lines.size());
    // (Within a hundredth: the design's noise and frizz are scene units.)
    EXPECT_NEAR(longer.lines[5].back()[0], drawn.lines[5].back()[0], 0.01f);
    EXPECT_NEAR(longer.lines[5].back()[1], drawn.lines[5].back()[1], 0.01f);

    // A colored design colors its barbs; a design that is no graph says why.
    const FeatherPreview barred = featherDesignPreview(presetDesign("barred"));
    ASSERT_EQ(barred.error, "");
    ASSERT_EQ(barred.colors.size(), barred.lines.size());
    EXPECT_EQ(barred.colors[3].size(), barred.lines[3].size());
    EXPECT_NE(featherDesignPreview("{nope").error, "");
}

TEST(FeatherDesigner, TraceTheBarbsIntoAShape) {
    const std::string contour = presetDesign("contour");
    const FeatherPreview plain = featherDesignPreview(contour);
    const FeatherShape traced = traceFeatherShape(plain, 4);
    ASSERT_FALSE(traced.empty());
    const std::vector<FeatherPoint>& outline = traced.outline(1);
    ASSERT_EQ(outline.size(), 6u);
    EXPECT_EQ(outline.front()[1], 0.0f);
    EXPECT_EQ(outline.back()[1], 0.0f);
    EXPECT_GT(outline[2][1], 0.05f);
    // Grown from the traced shape, the feather keeps about its size.
    const FeatherPreview again = featherDesignPreview(contour, featherShapeToJson(traced));
    ASSERT_EQ(again.error, "");
    auto widest = [](const FeatherPreview& p) {
        float most = 0.0f;
        for (std::size_t i = 0; i < p.lines.size(); ++i) {
            if (p.kinds[i] == FeatherPreview::barb) most = std::max(most, std::abs(p.lines[i].back()[1]));
        }
        return most;
    };
    EXPECT_NEAR(widest(again), widest(plain), 0.35f * widest(plain));
    EXPECT_TRUE(traceFeatherShape(FeatherPreview{}).empty());
    // Into a design's params and back.
    const std::string shaped = withFeatherShape(contour, featherShapeToJson(traced));
    EXPECT_EQ(featherShapeOf(shaped), featherShapeToJson(traced));
    EXPECT_EQ(featherShapeOf(contour), "");
}

}  // namespace
}  // namespace groomlab
