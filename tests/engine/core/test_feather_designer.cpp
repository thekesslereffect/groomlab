// SPDX-License-Identifier: Apache-2.0
// The Feather Designer's canvas model (feather_designer.h, issue 178): hits, edits, the preview
// of a design and a shape traced from its barbs.

#include <gtest/gtest.h>

#include <cmath>
#include <cstdlib>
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
    setFeatherNotchDepth(shape, 0, 0.7f);
    EXPECT_EQ(shape.notches[0].depth, 0.7f);
    setFeatherNotchDepth(shape, 0, 3.0f);
    EXPECT_EQ(shape.notches[0].depth, 1.0f) << "no deeper than the whole barb";
    EXPECT_EQ(featherShapeFromJson(featherShapeToJson(shape)).notches[0], shape.notches[0]) << "its depth saved";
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
    // Three flow lines along barbs over each vane drawn (one side, mirrored), each from the
    // shaft out; grown from them the barbs leave the shaft about as the params turn them.
    ASSERT_EQ(traced.flow.size(), traced.left.empty() ? 3u : 6u);
    for (const FeatherFlow& line : traced.flow) {
        ASSERT_GE(line.points.size(), 2u);
        EXPECT_EQ(line.points.front()[1], 0.0f);
        EXPECT_GT(line.points.back()[1], 0.05f);
    }
    EXPECT_EQ(traceFeatherShape(plain, 4, 0).flow.size(), 0u);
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
    EXPECT_NE(featherShapeOf(contour), "") << "the preset opens drawn (its traced shape)";
}

TEST(FeatherDesigner, OnlyTheVaneIsDrawn) {
    // The afterfeather design: a vane, a fluffy afterfeather off the same shafts, and barbules on
    // the fluff. The drawing shapes the vane alone; the preview tells its barbs apart; a trace
    // reads them only, and grown from it the fluff is as its params grow it.
    const std::string params = presetDesign("afterfeather");
    const std::string shaped = withFeatherShape(params, featherShapeToJson(starterFeatherShape()));
    EXPECT_EQ(featherShapeOf(shaped), featherShapeToJson(starterFeatherShape()));
    int withShape = 0;
    const json design = json::parse(shaped);
    for (const json& n : design["definition"]["graph"]["nodes"]) {
        if (n.value("type", std::string()) != "Propagate") continue;
        const bool has = !n["params"].value("shape", std::string()).empty();
        withShape += has ? 1 : 0;
        EXPECT_EQ(has, n.value("name", std::string()) == "vane") << n.value("name", std::string());
    }
    EXPECT_EQ(withShape, 1);
    const FeatherPreview plain = featherDesignPreview(params, std::nullopt, 0.8f);
    ASSERT_EQ(plain.error, "");
    ASSERT_EQ(plain.vane.size(), plain.lines.size());
    auto count = [](const FeatherPreview& p, bool vane) {
        int n = 0;
        for (std::size_t i = 0; i < p.lines.size(); ++i) n += p.kinds[i] != FeatherPreview::shaft && (p.vane[i] != 0) == vane ? 1 : 0;
        return n;
    };
    EXPECT_GT(count(plain, true), 40);
    EXPECT_GT(count(plain, false), 40);
    const FeatherShape traced = traceFeatherShape(plain);
    ASSERT_FALSE(traced.empty());
    // (Its outline through the vane's tips: the vane starts a fifth up the shaft, the fluff below.)
    EXPECT_GT(traced.outline(1).front()[0], 0.15f);
    const FeatherPreview again = featherDesignPreview(params, featherShapeToJson(traced), 0.8f);
    ASSERT_EQ(again.error, "");
    EXPECT_EQ(count(again, false), count(plain, false)) << "the fluff as its params grow it";
}

// With GROOMLAB_FEATHER_PICTURES set to a folder, feather_trace.svg there: each preset design as
// its params grow it (gray) under the shape traced from it as it grows (dark; its flow lines blue,
// its outline red). For looking at, not checking.
TEST(FeatherDesigner, TracePicture) {
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4996)  // std::getenv, read-only
#endif
    const char* dir = std::getenv("GROOMLAB_FEATHER_PICTURES");
#ifdef _MSC_VER
#pragma warning(pop)
#endif
    if (!dir || !*dir) GTEST_SKIP() << "set GROOMLAB_FEATHER_PICTURES to a folder to write the picture";
    const float scale = 300.0f, cell = 1.0f;
    const std::vector<std::string> names = {"contour", "barred", "flight", "afterfeather"};
    std::ostringstream body;
    auto polyline = [&](const std::vector<CanvasPoint>& pts, float x0, const char* color, float width, float opacity) {
        body << "<polyline fill=\"none\" stroke=\"" << color << "\" stroke-width=\"" << width << "\" stroke-opacity=\"" << opacity
             << "\" points=\"";
        for (const CanvasPoint& p : pts) body << (x0 + p[1]) * scale << ',' << (1.1f - p[0]) * scale << ' ';
        body << "\"/>\n";
    };
    for (std::size_t d = 0; d < names.size(); ++d) {
        const float x0 = cell * (static_cast<float>(d) + 0.5f);
        const std::string params = presetDesign(names[d]);
        const FeatherPreview plain = featherDesignPreview(params, std::nullopt, 0.8f);
        const FeatherShape traced = traceFeatherShape(plain);
        const FeatherPreview again = featherDesignPreview(params, featherShapeToJson(traced), 0.8f);
        for (const auto& line : plain.lines) polyline(line, x0, "#b8b8b8", 2.5f, 1.0f);
        for (const auto& line : again.lines) polyline(line, x0, "#3a2a1a", 0.8f, 0.9f);
        for (const int side : {-1, 1}) {
            std::vector<CanvasPoint> pts;
            const FeatherOutline outline(traced.outline(side));
            for (const FeatherPoint& p : outline.curve()) pts.push_back({p[0], p[1] * static_cast<float>(side)});
            polyline(pts, x0, "#d6453d", 1.5f, 0.8f);
        }
        for (const FeatherFlow& flow : traced.flow) {
            for (const int side : {flow.side, traced.left.empty() ? -flow.side : flow.side}) {
                std::vector<CanvasPoint> pts;
                const FeatherOutline curve(flow.points);
                for (const FeatherPoint& p : curve.curve()) pts.push_back({p[0], p[1] * static_cast<float>(side)});
                polyline(pts, x0, "#2f6fd6", 2.0f, 0.9f);
            }
        }
        body << "<text x=\"" << (x0 - 0.45f) * scale << "\" y=\"20\" font-family=\"Segoe UI, Arial\" font-size=\"15\">" << names[d]
             << ": params (gray), traced (dark)</text>\n";
    }
    std::filesystem::create_directories(dir);
    std::ofstream out(std::filesystem::path(dir) / "feather_trace.svg");
    out << "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" << cell * static_cast<float>(names.size()) * scale << "\" height=\"" << 1.2f * scale
        << "\">\n<rect width=\"100%\" height=\"100%\" fill=\"#fbfaf7\"/>\n"
        << body.str() << "</svg>\n";
}

}  // namespace
}  // namespace groomlab
