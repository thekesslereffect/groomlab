// SPDX-License-Identifier: Apache-2.0
// The groom editor's tool overlay (engine/editor tool_overlay.h), every host's: one ring (its
// circles in pixels) and one overlay of colored lines (the ring laid in the world, facing the
// camera, as wide as the brush there).

#include <gtest/gtest.h>

#include "groomlab/editor/tool_overlay.h"
#include "groomlab/editor/tool_select.h"
#include "../core/test_helpers.h"

using namespace groomlab;

TEST(ToolOverlay, TheRingHasAHaloAndTheFalloffAndADotForTheToolsThatMakeGuides) {
    BrushToolSettings s;
    s.setMode("comb");
    s.setScreenRadius(40.0f);
    s.setHardness(0.5f);
    const std::vector<RingCircle> ring = brushRing(s);
    ASSERT_EQ(ring.size(), 8u) << "the ring and the falloff ring, each with its halo";
    EXPECT_FLOAT_EQ(ring[2].radius, 40.0f);
    EXPECT_TRUE(ring[0].halo);
    EXPECT_FALSE(ring[2].dashed);
    EXPECT_TRUE(ring[6].dashed) << "the falloff ring";
    EXPECT_FLOAT_EQ(ring[6].radius, 20.0f);
    // Ctrl held: dashed and red.
    const std::vector<RingCircle> reverse = brushRing(s, RingHint::Reverse);
    EXPECT_TRUE(reverse[2].dashed);
    EXPECT_GT(reverse[2].color[0], 0.8f);
    s.setHardness(1.0f);
    EXPECT_EQ(brushRing(s).size(), 4u) << "no falloff ring at full hardness";
    s.setMode("place");
    ASSERT_EQ(brushRing(s).size(), 1u);
    EXPECT_FLOAT_EQ(brushRing(s)[0].radius, 6.0f);
    s.setMode("part");
    EXPECT_EQ(brushRing(s).size(), 1u) << "a tool with no radius: the dot (the core's showsBrushCircle)";
    s.setMode("clone");
    EXPECT_FLOAT_EQ(brushRing(s)[2].radius, 40.0f) << "Clone takes the guides in its circle";
}

TEST(ToolOverlay, TheRingLiesWhereTheHostPutsItAsWideAsTheBrush) {
    BrushTool tool;
    tool.settings.setMode("comb");
    tool.settings.setScreenRadius(50.0f);
    tool.settings.setHardness(1.0f);
    const ToolView view = ToolView::fromMatrix(test::lookAtProjection({0.0f, 0.0f, 10.0f}, {0.0f, 0.0f, 0.0f}, 45.0, 1.0), 400.0, 400.0);
    OverlayRequest request;
    request.x = 200.0f;
    request.y = 200.0f;
    request.offScalp = [](float, float, Vec3f& at) {
        at = Vec3f{0.0f, 0.0f, 0.0f};
        return true;
    };
    SeamCache seam;
    const BrushOverlay drawn = brushOverlay(tool, nullptr, view, request, seam);
    ASSERT_TRUE(drawn.ring);
    EXPECT_FALSE(drawn.ringOnScalp);
    EXPECT_NEAR(drawn.ringRadius, worldRadiusAt(view, {0.0f, 0.0f, 0.0f}, 200.0f, 200.0f, 50.0f), 1e-5f);
    EXPECT_FALSE(drawn.lines.positions.empty());
    EXPECT_TRUE(drawn.lines.overlay);
    // Nowhere to put it: no ring.
    request.offScalp = nullptr;
    EXPECT_FALSE(brushOverlay(tool, nullptr, view, request, seam).ring);
}

TEST(ToolOverlay, APickOfNothingSoloesOnlyAPlainOne) {
    EXPECT_TRUE(pickSoloes({}, SelectMode::Replace));
    EXPECT_FALSE(pickSoloes({}, SelectMode::Add));
    EXPECT_TRUE(pickSoloes({3}, SelectMode::Toggle));
}

// Place Scales' overlay (every world-drawing host's): a cross at each placed base, the footprint
// while placing, the removing stroke's circle with the bases it takes in red.
TEST(ToolOverlay, PlacingScalesDrawsTheBasesTheFootprintAndTheRemovingReach) {
    const MeshPtr plane = test::makePlane(8, 4.0f);
    ToolView view;  // (seen from above, a pixel a hundredth of a unit: no projection, the crosses' fallback size)
    view.hostRay = [](float x, float y, Vec3f& origin, Vec3f& direction) {
        origin = {x / 100.0f, 10.0f, 4.0f - y / 100.0f};
        direction = {0, -1, 0};
        return true;
    };
    view.hostCamera = [](Vec3f& eye, Vec3f& look, bool& ortho) {
        eye = {2, 10, 2};
        look = {0, -1, 0};
        ortho = true;
        return true;
    };
    PlacingSettings settings;
    ScalePlacingTool tool;
    EXPECT_TRUE(placingOverlay(tool, *plane, "[]", settings, view).positions.empty()) << "idle, nothing placed";
    ASSERT_TRUE(tool.press(view, *plane, 200, 300, false));
    tool.drag(view, *plane, 300, 300);
    const DisplayGeometry footprint = placingOverlay(tool, *plane, "[]", settings, view);
    EXPECT_EQ(footprint.positions.size(), (5u + 2u) * 3u) << "the outline (closed) and the spine";
    EXPECT_TRUE(footprint.overlay);
    const std::string placed = tool.release(*plane, "[]", settings);
    ASSERT_FALSE(placed.empty());
    EXPECT_EQ(placingOverlay(tool, *plane, placed, settings, view).positions.size(), 4u * 3u) << "a cross at the base";
    ASSERT_TRUE(tool.press(view, *plane, 202, 301, true));
    const DisplayGeometry removing = placingOverlay(tool, *plane, placed, settings, view);
    EXPECT_EQ(removing.positions.size(), (4u + 33u) * 3u) << "the cross and the reach";
    ASSERT_FALSE(removing.colors.empty());
    EXPECT_FLOAT_EQ(removing.colors[0], 1.0f);
    EXPECT_LT(removing.colors[1], 0.3f) << "the base it takes in red";
}
