// SPDX-License-Identifier: Apache-2.0
// The core's interactive tools (stroke.h) driven from screen points on a GroomSession, scripted
// strokes, edits, undo, and guide picking in a view (guide_selection.h).

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <set>

#include "groomlab/brush.h"
#include "groomlab/clone.h"
#include "groomlab/curve.h"
#include "groomlab/groom_session.h"
#include "groomlab/guide_selection.h"
#include "groomlab/random.h"
#include "groomlab/scalp_maps.h"
#include "groomlab/stroke.h"
#include "test_helpers.h"

namespace groomlab {
namespace {

TEST(Stroke, ToolColorsAreEveryHosts) {
    // The ring, the path and the hover lines every host draws (stroke.h): Maya's colors.
    using Color = std::array<float, 3>;
    BrushToolSettings s;
    s.setMode("comb");
    EXPECT_EQ(brushRingColor(s), (Color{1.0f, 0.8f, 0.2f}));
    EXPECT_EQ(brushHoverColor(s), (Color{1.0f, 1.0f, 1.0f}));
    s.setMode("erase");
    EXPECT_EQ(brushRingColor(s), (Color{1.0f, 0.3f, 0.3f}));
    EXPECT_EQ(brushHoverColor(s), (Color{1.0f, 0.35f, 0.3f}));
    s.setMode("place");
    EXPECT_EQ(brushRingColor(s), (Color{0.3f, 1.0f, 0.4f}));
    s.setMode("part");
    EXPECT_EQ(brushRingColor(s), (Color{1.0f, 0.3f, 0.3f}));
    s.setMode("flow");
    EXPECT_EQ(brushRingColor(s), (Color{1.0f, 0.55f, 0.1f}));
    EXPECT_EQ(brushPathColor(s), (Color{1.0f, 0.3f, 0.3f}));  // a part or flow stroke's path: red
}

// The unit sphere with UVs (u around, v from the bottom pole up).
std::shared_ptr<const ScalpMesh> sphereWithUVs(int rings = 24, int segments = 48) {
    auto base = test::makeSphere(rings, segments);
    auto mesh = std::make_shared<ScalpMesh>(*base);
    std::vector<std::array<float, 2>> uvs;
    for (const ScalpMesh::Triangle& t : mesh->triangles()) {
        for (const int v : {t[0], t[1], t[2]}) {
            const int r = v / (segments + 1), s = v % (segments + 1);
            uvs.push_back({static_cast<float>(s) / segments, 1.0f - static_cast<float>(r) / rings});
        }
    }
    mesh->setCornerUVs(std::move(uvs));
    return mesh;
}

GuideHierarchy groomOn(const ScalpMesh& scalp, int primaries, std::size_t children, std::uint64_t seed = 5) {
    GuideHierarchy h;
    const GroupId primary = h.addGroup("primary");
    Rng rng(seed);
    for (int i = 0; i < primaries; ++i) {
        const Vec3f n = Vec3f(rng.uniform(-1, 1), rng.uniform(0.3f, 1), rng.uniform(0.2f, 1)).normalized();
        h.addGuide(primary, test::straightCurve(n, n * 0.6f + Vec3f(0.05f, 0.1f, 0.05f), 10));
    }
    h.evaluate(&scalp);
    if (children > 0) {
        ChildGenerationParams p;
        p.count = children;
        h.generateChildren(primary, "children", p);
        h.evaluate(&scalp);
    }
    return h;
}

struct Groom {
    MeshPtr scalp;
    std::unique_ptr<GroomSession> session;
    std::unique_ptr<SessionStrokeHost> host;
    explicit Groom(int primaries = 40, std::size_t children = 0, const std::string& maps = {}) : scalp(sphereWithUVs()) {
        GroomData data;
        data.scalp = scalp;
        data.hierarchyJson = groomOn(*scalp, primaries, children).toJson();
        session = std::make_unique<GroomSession>(std::move(data));
        if (!maps.empty()) session->setScalpMapsJson(maps);
        host = std::make_unique<SessionStrokeHost>(*session);
    }
    std::string guides() const { return session->data().hierarchyJson; }
};

ToolView frontView() { return ToolView::fromMatrix(test::lookAtProjection({0, 1.2f, 4}, {0, 0.6f, 0}, 40.0, 1.0), 800, 800); }

// The view's pixels of `n` points from a to b (world).
std::vector<std::array<float, 2>> screenLine(const ToolView& view, const Vec3f& a, const Vec3f& b, int n) {
    float ax = 0, ay = 0, bx = 0, by = 0;
    view.project(a, ax, ay);
    view.project(b, bx, by);
    std::vector<std::array<float, 2>> out;
    for (int k = 0; k < n; ++k) {
        const float t = static_cast<float>(k) / static_cast<float>(n - 1);
        out.push_back({std::round(ax + (bx - ax) * t), std::round(ay + (by - ay) * t)});
    }
    return out;
}

// The same view without its matrix: the host's projection and rays (serial weights, nothing
// culled by bounds), as a host whose matrix could not be checked.
ToolView hostOnly(const ToolView& view) {
    ToolView out;
    const ViewProjection projection = view.projection;
    out.hostProject = [projection](const Vec3f& p, float& x, float& y) { return projection.project(p, x, y); };
    out.hostRay = [view](float x, float y, Vec3f& o, Vec3f& d) { return view.ray(x, y, o, d); };
    out.hasCamera = view.hasCamera;
    out.eye = view.eye;
    out.viewDirection = view.viewDirection;
    return out;
}

TEST(Stroke, TheSmoothBrushSmoothsAMapOnlyWhenPaintingIt) {
    // A map painted (a density map, say) leaves paintKind naming it: the Smooth brush picked as a
    // tool, and Shift+drag with a guide brush, smooth the guides all the same; Shift+drag while
    // painting, or a scripted Smooth naming the map, smooth the map.
    BrushToolSettings s;
    s.paintKind = "vertices";
    s.brush.attribute = "density";
    s.setMode("smooth");
    EXPECT_FALSE(s.paintsScalp()) << "the Smooth brush: the guides";
    s.setMode("comb");
    useShiftSmoothing(s.brush);
    EXPECT_EQ(s.brush.mode, BrushMode::Smooth);
    EXPECT_FALSE(s.paintsScalp()) << "Shift+drag combing: the guides";
    endShiftSmoothing(s.brush, BrushMode::Comb);
    s.setMode("paint");
    EXPECT_TRUE(s.paintsScalp());
    useShiftSmoothing(s.brush);
    EXPECT_TRUE(s.paintsScalp()) << "Shift+drag painting: the map";
    endShiftSmoothing(s.brush, BrushMode::Attribute);
    EXPECT_FALSE(s.brush.smoothMap);
    s.setMode("smooth");
    s.smoothNamedMap();
    EXPECT_TRUE(s.paintsScalp()) << "a scripted Smooth naming the map: the map";
    BrushToolSettings guides;
    guides.setMode("smooth");
    guides.smoothNamedMap();
    EXPECT_FALSE(guides.paintsScalp()) << "naming no map: the guides";
}

TEST(ToolView, CameraAndRaysFromTheMatrix) {
    const Vec3f eye{0, 1.2f, 4}, target{0, 0.6f, 0};
    const ToolView view = frontView();
    ASSERT_TRUE(view.hasCamera);
    EXPECT_FALSE(view.orthographic);
    EXPECT_NEAR((view.eye - eye).length(), 0.0f, 1e-3f);
    EXPECT_NEAR(view.viewDirection.dot((target - eye).normalized()), 1.0f, 1e-5f);
    // The ray under a point's pixel passes through it.
    const Vec3f p{0.3f, 0.9f, 0.6f};
    float x = 0, y = 0;
    ASSERT_TRUE(view.project(p, x, y));
    Vec3f o, d;
    ASSERT_TRUE(view.ray(x, y, o, d));
    const Vec3f toP = p - o;
    EXPECT_NEAR((o + d * toP.dot(d) - p).length(), 0.0f, 1e-4f);
}

// The brush ring's world radius (what every host draws and the brush's map dabs touch): the ray
// a radius to the right of the center's pixel meets the plane through the center facing the
// camera there, so that point projects a radius away; none behind the camera.
TEST(ToolView, WorldRadiusIsTheRingsEdge) {
    const ToolView view = frontView();
    const Vec3f center{0.1f, 0.7f, 0.2f};
    float x = 0, y = 0;
    ASSERT_TRUE(view.project(center, x, y));
    for (float pixels : {1.0f, 25.0f, 60.0f, 200.0f}) {
        const float radius = worldRadiusAt(view, center, x, y, pixels);
        ASSERT_GT(radius, 0.0f);
        // A point that far from the center across the view lands a radius away on screen.
        const Vec3f across = view.viewDirection.cross(Vec3f{0, 1, 0}).normalized();
        float px = 0, py = 0, qx = 0, qy = 0;
        ASSERT_TRUE(view.project(center + across * radius, px, py));
        ASSERT_TRUE(view.project(center - across * radius, qx, qy));
        EXPECT_NEAR(0.5f * std::hypot(px - qx, py - qy), pixels, 0.02f * pixels + 0.05f) << pixels;
    }
    EXPECT_EQ(worldRadiusAt(view, Vec3f{0, 1.2f, 9}, x, y, 60.0f), 0.0f);  // behind the camera
}

// The settings every host sets, kept in range the same way (Maya's flags, Blender's settings).
TEST(Stroke, ToolSettingsStayInRange) {
    BrushToolSettings s;
    s.setScreenRadius(0.2f);
    EXPECT_EQ(s.screenRadius, 1.0f);
    s.setSegments(0);
    EXPECT_EQ(s.place.segments, 1);
    s.setPaintResolution(1);
    EXPECT_EQ(s.paintResolution, 4);
    s.setPaintResolution(100000);
    EXPECT_EQ(s.paintResolution, 16384);
    s.setHardness(1.5f);
    EXPECT_EQ(s.brush.hardness, 1.0f);
    s.setSmoothStrength(-1.0f);
    EXPECT_EQ(s.smoothStrength, 0.0f);
    s.setPaintColor({-0.5f, 0.25f, 2.0f, 1.0f});
    EXPECT_EQ(s.paintColor, (PaintColor{0.0f, 0.25f, 1.0f, 1.0f}));
}

TEST(ToolView, PixelsAsWorldToViewGivesThem) {
    const ViewProjection view(test::lookAtProjection({0, 1, 5}, {0, 0.5f, 0}, 40.0, 1.0), 640, 480);
    int ix = 0, iy = 0;
    float fx = 0, fy = 0;
    const Vec3f p{0.37f, 0.81f, 0.2f};
    ASSERT_TRUE(view.projectPixel(p, ix, iy));
    ASSERT_TRUE(view.project(p, fx, fy));
    EXPECT_EQ(ix, static_cast<int>(fx));  // truncated
    EXPECT_EQ(iy, static_cast<int>(fy));
    EXPECT_FALSE(view.projectPixel({50.0f, 0.5f, 0.0f}, ix, iy));  // outside the view: no pixel
    EXPECT_TRUE(view.project({50.0f, 0.5f, 0.0f}, fx, fy));        // ... though in front of the camera
    EXPECT_FALSE(view.projectPixel({0.0f, 1.0f, 9.0f}, ix, iy));   // behind it
}

TEST(Stroke, CombOnASessionCommitsOneUndoableEdit) {
    Groom g;
    const std::string before = g.guides();
    const ToolView view = frontView();
    BrushTool tool;
    tool.settings.setMode("comb");
    tool.settings.screenRadius = 120.0f;
    ASSERT_TRUE(tool.stroke(*g.host, view, screenLine(view, {-0.5f, 1.1f, 0.6f}, {0.5f, 1.1f, 0.6f}, 16)));
    ASSERT_EQ(g.host->edits().size(), 1u);
    const StrokeEdit& edit = g.host->edits().back();
    EXPECT_EQ(edit.mode, "comb");
    ASSERT_TRUE(edit.text(StrokeField::Guides).set);
    EXPECT_FALSE(edit.text(StrokeField::Parts).set);
    EXPECT_EQ(edit.text(StrokeField::Guides).before, before);
    const std::string after = g.guides();
    EXPECT_NE(after, before);
    EXPECT_EQ(after, edit.text(StrokeField::Guides).after);
    EXPECT_FALSE(g.session->hasPreview());  // the preview went with the commit
    ASSERT_TRUE(g.host->undo());
    EXPECT_EQ(g.guides(), before);
    ASSERT_TRUE(g.host->redo());
    EXPECT_EQ(g.guides(), after);
    // A stroke off the groom changes nothing and commits nothing.
    EXPECT_FALSE(tool.stroke(*g.host, view, {{2, 2}, {30, 2}}));
    EXPECT_EQ(g.host->edits().size(), 1u);
}

TEST(Stroke, UndoBringsBackGuidesAndMapsHandedOverAsObjects) {
    // A session given its guides as a hierarchy and its maps as maps (no texts): undo sets them
    // back as they were (the maps as they are stored: values to 1/1000).
    Groom g;
    const std::string original = g.session->storedHierarchy()->toJson();
    g.session->setHierarchy(std::make_shared<const GuideHierarchy>(*g.session->storedHierarchy()));
    ScalpMaps maps;
    maps.maps["crown"] = ScalpMapEntry{"vertices", std::vector<float>(g.scalp->pointCount(), 0.123456f), ""};
    g.session->setScalpMaps(maps);
    const ToolView view = frontView();
    BrushTool tool;
    tool.settings.setMode("comb");
    tool.settings.screenRadius = 120.0f;
    ASSERT_TRUE(tool.stroke(*g.host, view, screenLine(view, {-0.5f, 1.1f, 0.6f}, {0.5f, 1.1f, 0.6f}, 12)));
    tool.settings.setMode("paint");
    tool.settings.paintKind = "vertices";
    tool.settings.brush.attribute = "crown";
    ASSERT_TRUE(tool.stroke(*g.host, view, screenLine(view, Vec3f(-0.2f, 0.9f, 0.5f).normalized(), Vec3f(0.2f, 0.9f, 0.5f).normalized(), 6)));
    ASSERT_TRUE(g.host->undo());
    EXPECT_EQ(g.session->scalpMaps().maps.at("crown").values, ScalpMaps::fromJson(maps.toJson()).maps.at("crown").values);
    ASSERT_TRUE(g.host->undo());
    EXPECT_EQ(g.session->storedHierarchy()->toJson(), original);
}

TEST(Stroke, TheMatrixAndTheHostsProjectionStrokeAlike) {
    // Weights read from the matrix (parallel, culled by bounds) or through the host's projection
    // (serial, nothing culled): the same guides, by the same amounts, Mask by scalp on.
    const ToolView view = frontView();
    std::string results[2];
    for (int k = 0; k < 2; ++k) {
        Groom g(30, 4);
        BrushTool tool;
        tool.settings.setMode("comb");
        tool.settings.brush.level = -1;
        tool.settings.screenRadius = 150.0f;
        const ToolView used = k == 0 ? view : hostOnly(view);
        ASSERT_EQ(used.parallelWeights(), k == 0);
        ASSERT_TRUE(tool.stroke(*g.host, used, screenLine(view, {-0.6f, 1.0f, 0.7f}, {0.6f, 1.0f, 0.7f}, 20)));
        results[k] = g.guides();
    }
    EXPECT_EQ(results[0], results[1]);
}

TEST(Stroke, ScriptedCombIsTheCoreStroke) {
    Groom g;
    const std::vector<Vec3f> path{{-0.4f, 1.1f, 0.5f}, {0.0f, 1.2f, 0.55f}, {0.4f, 1.1f, 0.5f}};
    BrushToolSettings s;
    s.setMode("comb");
    s.brush.radius = 0.4f;
    s.brush.strength = 0.8f;
    GuideHierarchy direct(*g.session->authoredHierarchy());
    applyBrushStroke(direct, g.scalp.get(), s.brush, path);
    EXPECT_EQ(scriptedStroke(*g.host, s, path), 0u);
    EXPECT_EQ(g.guides(), direct.toJson());
    ASSERT_TRUE(g.host->undo());
    EXPECT_NE(g.guides(), direct.toJson());
}

TEST(Stroke, CtrlIsTheOppositeShiftSmooths) {
    const ToolView view = frontView();
    const auto path = screenLine(view, {-0.3f, 1.1f, 0.6f}, {0.3f, 1.1f, 0.6f}, 12);
    // Ctrl is every brush's opposite: Lift lays the guides down.
    std::string lifted, laid;
    for (const bool ctrl : {false, true}) {
        Groom g;
        BrushTool tool;
        tool.settings.setMode("lift");
        tool.settings.screenRadius = 150.0f;
        ASSERT_TRUE(tool.stroke(*g.host, view, path, 1.0f, ctrl ? kStrokeCtrl : 0u));
        (ctrl ? laid : lifted) = g.guides();
    }
    EXPECT_NE(lifted, laid);
    // Comb has no opposite: Ctrl leaves it as it is.
    std::string combed, ctrlCombed;
    for (const bool ctrl : {false, true}) {
        Groom g;
        BrushTool tool;
        tool.settings.setMode("comb");
        tool.settings.screenRadius = 150.0f;
        ASSERT_TRUE(tool.stroke(*g.host, view, path, 1.0f, ctrl ? kStrokeCtrl : 0u));
        (ctrl ? ctrlCombed : combed) = g.guides();
    }
    EXPECT_EQ(combed, ctrlCombed);
    // Shift smooths with every brush: a Comb stroke with Shift is a Smooth stroke (selecting is the
    // Select tool's).
    std::string shiftCombed, smoothed;
    for (const bool shift : {true, false}) {
        Groom g;
        BrushTool tool;
        tool.settings.setMode(shift ? "comb" : "smooth");
        tool.settings.screenRadius = 150.0f;
        tool.settings.brush.stretch = false;  // (with Stretch, Shift relaxes and drops points: below)
        ASSERT_TRUE(tool.stroke(*g.host, view, path, 1.0f, shift ? kStrokeShift : 0u));
        EXPECT_EQ(tool.settings.modeName(), shift ? "comb" : "smooth");  // (Comb again after it)
        (shift ? shiftCombed : smoothed) = g.guides();
    }
    EXPECT_EQ(shiftCombed, smoothed);
    EXPECT_NE(shiftCombed, combed);
    // Painting a guide attribute (Freeze), Ctrl is the opposite: it unfreezes.
    std::string frozen, thawed;
    for (const bool ctrl : {false, true}) {
        Groom g;
        BrushTool tool;
        tool.settings.setMode("paint");  // the Freeze tool: Paint on the guides' freeze mask
        tool.settings.brush.attribute = "freeze";
        tool.settings.brush.value = 1.0f;
        tool.settings.paintKind = "guides";
        tool.settings.screenRadius = 150.0f;
        if (ctrl) ASSERT_TRUE(tool.stroke(*g.host, view, path, 1.0f, 0u));  // frozen first, then Ctrl unfreezes
        ASSERT_TRUE(tool.stroke(*g.host, view, path, 1.0f, ctrl ? kStrokeCtrl : 0u));
        (ctrl ? thawed : frozen) = g.guides();
    }
    EXPECT_NE(frozen, thawed);
    // The Shape brush: Ctrl shrinks the tubes it grows.
    std::string grown, shrunk;
    for (const bool ctrl : {false, true}) {
        Groom g;
        BrushTool tool;
        tool.settings.setMode("shape");
        tool.settings.brush.strength = 0.5f;
        tool.settings.screenRadius = 150.0f;
        ASSERT_TRUE(tool.stroke(*g.host, view, path, 1.0f, ctrl ? kStrokeCtrl : 0u));
        const GuideHierarchy h = GuideHierarchy::fromJson(g.guides());
        float width = 0.0f;
        for (const HierarchyGuide& guide : h.guides()) {
            for (const float w : guide.tube.width) width += w;
        }
        (ctrl ? shrunk : grown) = std::to_string(width);
    }
    EXPECT_GT(std::stof(grown), std::stof(shrunk));
    // A guide brush's Shift: a click does nothing, a drag smooths the guides (one step), the tool
    // Comb again after it.
    {
        Groom g(20, 3);
        BrushTool tool;
        tool.settings.setMode("comb");
        tool.settings.screenRadius = 150.0f;
        tool.press(*g.host, view, path[0][0], path[0][1], 1.0f, kStrokeShift);
        EXPECT_FALSE(tool.stroking());
        EXPECT_EQ(tool.release(*g.host, view), StrokeRelease::None);
        EXPECT_TRUE(g.host->edits().empty());
        tool.press(*g.host, view, path[0][0], path[0][1], 1.0f, kStrokeShift);
        for (std::size_t i = 1; i < path.size(); ++i) tool.drag(*g.host, view, path[i][0], path[i][1], 1.0f);
        EXPECT_TRUE(tool.stroking());
        EXPECT_EQ(tool.settings.modeName(), "smooth");
        EXPECT_EQ(tool.release(*g.host, view), StrokeRelease::Stroke);
        EXPECT_EQ(g.host->edits().size(), 1u);
        EXPECT_EQ(tool.settings.modeName(), "comb");
    }
    // Painting, Shift: a click does nothing (no stroke, no step), a drag smooths while the tool
    // stays the Paint brush.
    Groom g(20, 3);
    BrushTool tool;
    tool.settings.setMode("paint");
    tool.settings.brush.attribute = "mask";
    tool.settings.paintKind = "guides";
    tool.settings.screenRadius = 150.0f;
    tool.press(*g.host, view, path[0][0], path[0][1], 1.0f, kStrokeShift);
    EXPECT_FALSE(tool.stroking());
    EXPECT_EQ(tool.release(*g.host, view), StrokeRelease::None);
    const std::size_t clicked = g.host->edits().size();
    EXPECT_EQ(clicked, 0u);
    tool.press(*g.host, view, path[0][0], path[0][1], 1.0f, kStrokeShift);
    for (std::size_t i = 1; i < path.size(); ++i) tool.drag(*g.host, view, path[i][0], path[i][1], 1.0f);
    EXPECT_TRUE(tool.stroking());
    EXPECT_EQ(tool.settings.brush.mode, BrushMode::Smooth);
    EXPECT_EQ(tool.toolModeName(), "paint");
    tool.release(*g.host, view);
    EXPECT_EQ(tool.settings.brush.mode, BrushMode::Attribute);
}

// Whether a guide is frozen (its freeze attribute, or an ancestor's, at a half or more).
bool frozenGuide(const GuideHierarchy& h, const HierarchyGuide& guide) {
    float value = 0.0f;
    return h.effectiveAttribute(guide, "freeze", &value) && value >= 0.5f;
}

TEST(Stroke, CtrlShiftWithAGuideBrushPaintsTheSelectionTheRestFreeze) {
    // Ctrl and Shift together with a Shape or Trim brush (in either order: the press reads both)
    // paint the selection: the guides the circle passes over join it, shown as it goes; when it
    // ends every other guide is frozen (one undo step) and no guide moved. A drag over no guide
    // clears the selection and unfreezes all; a click on none changes nothing (issue #23: a click
    // a few pixels off a guide lost the selection). Shift alone still smooths.
    const ToolView view = frontView();
    const auto path = screenLine(view, {-0.3f, 1.1f, 0.6f}, {0.3f, 1.1f, 0.6f}, 12);
    for (const char* mode : {"comb", "cut"}) {
        Groom g;
        const std::string before = g.guides();
        BrushTool tool;
        tool.settings.setMode(mode);
        tool.settings.screenRadius = 40.0f;
        tool.press(*g.host, view, path[0][0], path[0][1], 1.0f, kStrokeShift | kStrokeCtrl);
        EXPECT_TRUE(tool.selectingPaint()) << mode;
        EXPECT_FALSE(tool.stroking());
        std::size_t shown = g.host->selectedGuides().size();
        for (std::size_t i = 1; i < path.size(); ++i) {
            tool.drag(*g.host, view, path[i][0], path[i][1], 1.0f);
            EXPECT_GE(g.host->selectedGuides().size(), shown);  // shown as it goes, only growing
            shown = g.host->selectedGuides().size();
        }
        EXPECT_EQ(tool.release(*g.host, view), StrokeRelease::Stroke);
        EXPECT_FALSE(tool.selectingPaint());
        const std::vector<GuideId> selected = g.host->selectedGuides();
        ASSERT_FALSE(selected.empty()) << mode;
        ASSERT_EQ(g.host->edits().size(), 1u);
        const GuideHierarchy h = GuideHierarchy::fromJson(g.guides());
        const std::set<GuideId> chosen(selected.begin(), selected.end());
        std::size_t frozen = 0;
        for (const HierarchyGuide& guide : h.guides()) {
            const bool isFrozen = frozenGuide(h, guide);
            EXPECT_EQ(isFrozen, !chosen.count(guide.id)) << mode << " guide " << guide.id;
            frozen += isFrozen ? 1 : 0;
        }
        EXPECT_GT(frozen, 0u);
        const GuideHierarchy old = GuideHierarchy::fromJson(before);
        for (std::size_t i = 0; i < h.guides().size(); ++i) {
            ASSERT_EQ(h.guides()[i].points.size(), old.guides()[i].points.size());
            for (std::size_t k = 0; k < h.guides()[i].points.size(); ++k) {
                EXPECT_LT((h.guides()[i].points[k] - old.guides()[i].points[k]).length(), 1e-5f) << "a selecting stroke moved a guide";
            }
        }
        // Another drag adds to the selection.
        const auto lower = screenLine(view, {-0.3f, 0.9f, 0.8f}, {0.3f, 0.9f, 0.8f}, 12);
        tool.press(*g.host, view, lower[0][0], lower[0][1], 1.0f, kStrokeCtrl | kStrokeShift);
        for (std::size_t i = 1; i < lower.size(); ++i) tool.drag(*g.host, view, lower[i][0], lower[i][1], 1.0f);
        tool.release(*g.host, view);
        const std::vector<GuideId> more = g.host->selectedGuides();
        EXPECT_GE(more.size(), selected.size());
        for (const GuideId id : selected) EXPECT_NE(std::find(more.begin(), more.end(), id), more.end());
        // A click on nothing (a corner of the view): nothing changes.
        const std::size_t steps = g.host->edits().size();
        tool.press(*g.host, view, 4.0f, 4.0f, 1.0f, kStrokeCtrl | kStrokeShift);
        EXPECT_EQ(tool.release(*g.host, view), StrokeRelease::None);
        EXPECT_EQ(g.host->selectedGuides(), more);
        EXPECT_EQ(g.host->edits().size(), steps);
        // A drag over nothing: the selection cleared, every guide unfrozen.
        tool.press(*g.host, view, 4.0f, 4.0f, 1.0f, kStrokeCtrl | kStrokeShift);
        for (int k = 1; k <= 8; ++k) tool.drag(*g.host, view, 4.0f + 8.0f * static_cast<float>(k), 4.0f, 1.0f);
        EXPECT_EQ(tool.release(*g.host, view), StrokeRelease::Stroke);
        EXPECT_TRUE(g.host->selectedGuides().empty());
        const GuideHierarchy thawed = GuideHierarchy::fromJson(g.guides());
        for (const HierarchyGuide& guide : thawed.guides()) EXPECT_FALSE(frozenGuide(thawed, guide));
        // Undo puts the freeze back.
        ASSERT_TRUE(g.host->undo());
        const GuideHierarchy again = GuideHierarchy::fromJson(g.guides());
        std::size_t refrozen = 0;
        for (const HierarchyGuide& guide : again.guides()) refrozen += frozenGuide(again, guide) ? 1 : 0;
        EXPECT_GT(refrozen, 0u);
    }
    // Not with other tools: Place's or Paint's Ctrl+Shift does what it did.
    for (const char* mode : {"paint", "place"}) {
        Groom g;
        BrushTool tool;
        tool.settings.setMode(mode);
        if (std::string(mode) == "paint") tool.settings.brush.attribute = "mask", tool.settings.paintKind = "guides";
        tool.press(*g.host, view, path[0][0], path[0][1], 1.0f, kStrokeShift | kStrokeCtrl);
        EXPECT_FALSE(tool.selectingPaint()) << mode;
        tool.release(*g.host, view);
        EXPECT_TRUE(g.host->selectedGuides().empty());
    }
}

TEST(Stroke, PaintingGuideWeightReshapesTheHairWhereGuidesGiveWay) {
    // + New Map > Guide weight: a vertex map wired to Interpolate's guideWeight, white (as before:
    // the hair unchanged); a stroke of black lets the guides there give way to their neighbours,
    // reshaping the hair round it, as a fresh session of the painted groom gives it.
    const ToolView view = frontView();
    const auto path = screenLine(view, Vec3f(-0.2f, 0.9f, 0.5f).normalized(), Vec3f(0.2f, 0.9f, 0.5f).normalized(), 8);
    Groom g(40);
    const std::vector<Vec3f> before = g.session->evaluate(ViewRequest{}).strands->positions();
    BrushTool tool;
    const PaintableSetting* setting = paintableSetting("guideWeight");
    ASSERT_TRUE(setting);
    const std::string node = firstNodeOfType(g.session->data().graphJson, setting->type);
    ASSERT_FALSE(node.empty());
    paintParamMap(*g.host, tool.settings, node, setting->param);
    const ViewResult& wired = g.session->evaluate(ViewRequest{});
    ASSERT_TRUE(wired.errors.empty()) << wired.errors[0];
    EXPECT_EQ(wired.strands->positions(), before) << "a white map weighs every guide alike";
    tool.settings.brush.value = 0.0f;
    tool.settings.brush.strength = 1.0f;
    tool.settings.brush.hardness = 1.0f;
    tool.settings.screenRadius = 60.0f;
    ASSERT_TRUE(tool.stroke(*g.host, view, path, 1.0f, 0u));
    const ViewResult& painted = g.session->evaluate(ViewRequest{});
    ASSERT_TRUE(painted.errors.empty()) << painted.errors[0];
    EXPECT_NE(painted.strands->positions(), before);
    GroomSession fresh(g.session->data());
    fresh.setScalpMapsJson(g.session->scalpMapsJson());
    EXPECT_EQ(fresh.evaluate(ViewRequest{}).strands->positions(), painted.strands->positions());
}

TEST(Stroke, CtrlTakesHairAwayOnADensityOrWidthMapWhateverTheValue) {
    // The tester's report: with the value lowered, Ctrl painted hair back in (toward 1 - value).
    // Ctrl takes away (toward 0) whatever the value; without Ctrl, toward the value. The map is
    // the one + New Map > for a setting makes (paintParamMap).
    const ToolView view = frontView();
    const auto path = screenLine(view, Vec3f(-0.2f, 0.9f, 0.5f).normalized(), Vec3f(0.2f, 0.9f, 0.5f).normalized(), 8);
    for (const char* brush : {"density", "width"}) {
        for (const bool ctrl : {false, true}) {
            SCOPED_TRACE(std::string(brush) + (ctrl ? " with Ctrl" : ""));
            Groom g(4);
            BrushTool tool;
            const PaintableSetting* setting = paintableSetting(brush);
            ASSERT_TRUE(setting);
            paintParamMap(*g.host, tool.settings, firstNodeOfType(g.session->data().graphJson, setting->type), setting->param);
            tool.settings.brush.value = 0.3f;
            tool.settings.brush.strength = 1.0f;
            tool.settings.brush.hardness = 1.0f;
            tool.settings.screenRadius = 60.0f;
            ASSERT_TRUE(tool.stroke(*g.host, view, path, 1.0f, ctrl ? kStrokeCtrl : 0u));
            const ScalpMaps& maps = g.session->scalpMaps();
            const std::string name = std::string(brush) == "density" ? "scatter_density" : "width_width";
            ASSERT_TRUE(maps.maps.count(name)) << g.session->scalpMapsJson();
            const std::vector<float>& values = maps.maps.at(name).values;
            ASSERT_FALSE(values.empty());
            EXPECT_EQ(*std::max_element(values.begin(), values.end()), 1.0f);  // white where the stroke did not go
            EXPECT_NEAR(*std::min_element(values.begin(), values.end()), ctrl ? 0.0f : 0.3f, 1e-4f);
        }
    }
}

TEST(Stroke, PickLevelAndHover) {
    Groom g(20, 4);
    const ToolView view = frontView();
    BrushTool tool;
    tool.settings.setMode("comb");
    tool.settings.screenRadius = 40.0f;
    // A child's tip: the pick is that child's level and group.
    const std::shared_ptr<const GuideHierarchy> h = g.session->hierarchy();
    const HierarchyGuide* child = nullptr;
    for (const HierarchyGuide& guide : h->guides()) {
        if (h->groupDepth(guide.group) == 1) {
            float x = 0, y = 0;
            if (view.project(guide.points.back(), x, y) && x > 50 && x < 750 && y > 50 && y < 750) {
                child = &guide;
                break;
            }
        }
    }
    ASSERT_NE(child, nullptr);
    float x = 0, y = 0;
    view.project(child->points.back(), x, y);
    const int level = tool.pickLevel(*g.host, view, x, y);
    EXPECT_GE(level, 0);
    EXPECT_EQ(tool.settings.brush.level, level);
    EXPECT_EQ(tool.pickLevel(*g.host, view, 2, 2), -2);
    // Hovering lights the brushable guides under the circle only.
    tool.settings.brush.level = -1;
    tool.settings.brush.group.clear();
    EXPECT_FALSE(tool.affectedLines(*g.host, view, x, y).empty());
    EXPECT_TRUE(tool.affectedLines(*g.host, view, 2, 2).empty());
    EXPECT_EQ(tool.affectedLines(*g.host, view, x, y).size(), tool.affectedLines(*g.host, hostOnly(view), x, y).size());
    // The guides hidden, or their Highlight off (the host's highlightsGuides): the hover draws none.
    g.host->setHighlightsGuides(false);
    EXPECT_TRUE(tool.affectedLines(*g.host, view, x, y).empty());
    g.host->setHighlightsGuides(true);

    // Issue 93: with guides selected (every other guide frozen), hover lights only what the
    // brush would edit: the selection, never the frozen guides under the circle.
    const std::size_t all = tool.affectedLines(*g.host, view, x, y).size();
    ASSERT_GT(all, 1u);
    GuideId far = kNoGuide;
    for (const HierarchyGuide& guide : h->guides()) {
        float gx = 0, gy = 0;
        if (view.project(guide.points.back(), gx, gy) && std::hypot(gx - x, gy - y) > 200.0f) {
            far = guide.id;
            break;
        }
    }
    ASSERT_NE(far, kNoGuide);
    const GuideId childId = child->id;  // the hierarchy is replaced by the selection's edit
    g.host->paintSelection({far}, true);
    EXPECT_TRUE(tool.affectedLines(*g.host, view, x, y).empty());
    g.host->paintSelection({childId}, true);
    EXPECT_EQ(tool.affectedLines(*g.host, view, x, y).size(), 1u);
    EXPECT_EQ(tool.affectedLines(*g.host, hostOnly(view), x, y).size(), 1u);
    // Selected Only without freezing: the mask decides the same way.
    g.host->paintSelection({}, true);
    EXPECT_EQ(tool.affectedLines(*g.host, view, x, y).size(), all);
    tool.settings.selectedOnly = true;
    g.host->paintSelection({childId}, false);  // the selection set, nothing frozen
    EXPECT_EQ(tool.affectedLines(*g.host, view, x, y).size(), 1u);
}

// Clone (issue 91): the guides under the circle and the guides under them.
std::size_t withDescendants(const GuideHierarchy& h, const std::vector<GuideId>& tops) {
    std::size_t n = 0;
    std::vector<GuideId> todo = tops;
    while (!todo.empty()) {
        const GuideId id = todo.back();
        todo.pop_back();
        ++n;
        for (const GuideId c : h.childrenOf(id)) todo.push_back(c);
    }
    return n;
}

TEST(Stroke, CloneCapturesAndSetsDownCopies) {
    Groom g(30, 3);
    const ToolView view = frontView();
    BrushTool tool;
    tool.settings.setMode("clone");
    EXPECT_EQ(tool.settings.modeName(), "clone");
    tool.settings.screenRadius = 60.0f;
    tool.settings.brush.level = 0;
    const std::shared_ptr<const GuideHierarchy> h0 = g.session->hierarchy();
    const std::size_t before = h0->guides().size();
    // A primary near the middle of the view as the source, one far from it as the destination.
    const HierarchyGuide* src = nullptr;
    float best = 1e9f, sx = 0, sy = 0;
    for (const HierarchyGuide& guide : h0->guides()) {
        float x = 0, y = 0;
        if (guide.isChild() || !view.project(guide.points.front(), x, y)) continue;
        const float d = std::hypot(x - 400.0f, y - 400.0f);
        if (d < best) best = d, src = &guide, sx = x, sy = y;
    }
    ASSERT_NE(src, nullptr);
    // A plain click with nothing captured sets nothing down.
    tool.press(*g.host, view, sx, sy, 1.0f, 0);
    EXPECT_EQ(tool.release(*g.host, view), StrokeRelease::None);
    EXPECT_EQ(g.session->hierarchy()->guides().size(), before);
    // Hover before a capture lights the guides it would take: rooted in the circle.
    EXPECT_FALSE(tool.affectedLines(*g.host, view, sx, sy).empty());
    // Ctrl+click: captured, nothing changed.
    tool.press(*g.host, view, sx, sy, 1.0f, kStrokeCtrl);
    EXPECT_EQ(tool.release(*g.host, view), StrokeRelease::None);
    const std::size_t captured = tool.clip().guides.size();
    ASSERT_GT(captured, 0u);
    EXPECT_EQ(g.session->hierarchy()->guides().size(), before);
    const std::size_t copies = withDescendants(*h0, tool.clip().guides);
    EXPECT_GT(copies, captured);  // the children come along
    // Hover now previews the copies at the cursor: one line per copy.
    const float dx = 120.0f, dy = -60.0f;
    EXPECT_EQ(tool.affectedLines(*g.host, view, sx + dx, sy + dy).size(), copies);
    // A click there: the copies set down, their roots on the scalp round the click.
    tool.press(*g.host, view, sx + dx, sy + dy, 1.0f, 0);
    EXPECT_EQ(tool.release(*g.host, view), StrokeRelease::Stroke);
    const std::shared_ptr<const GuideHierarchy> h1 = g.session->hierarchy();
    EXPECT_EQ(h1->guides().size(), before + copies);
    Vec3f origin, dir;
    SurfacePoint at;
    ASSERT_TRUE(view.ray(sx + dx, sy + dy, origin, dir) && g.scalp->intersectRay(origin, dir, &at));
    std::set<GuideId> old;
    for (const HierarchyGuide& guide : h0->guides()) old.insert(guide.id);
    std::size_t near = 0;
    for (const HierarchyGuide& guide : h1->guides()) {
        if (old.count(guide.id) || guide.isChild()) continue;
        EXPECT_NEAR((guide.points.front() - g.scalp->closestPoint(guide.points.front()).position).length(), 0.0f, 1e-3f);
        if ((guide.points.front() - at.position).length() < 0.5f) ++near;
        // The copy keeps its source's length (its shape carried, not remade).
        EXPECT_GT(arcLength(guide.points.data(), guide.points.size()), 0.3f);
    }
    EXPECT_EQ(near, captured);
    // One undo step.
    ASSERT_TRUE(g.host->undo());
    EXPECT_EQ(g.session->hierarchy()->guides().size(), before);
    // A drag spins the copies: the same count, other roots than an unspun click's.
    auto newRoots = [&] {
        std::vector<Vec3f> roots;
        for (const HierarchyGuide& guide : g.session->hierarchy()->guides()) {
            if (!old.count(guide.id) && !guide.isChild()) roots.push_back(guide.points.front());
        }
        return roots;
    };
    tool.press(*g.host, view, sx + dx, sy + dy, 1.0f, 0);
    tool.release(*g.host, view);
    const std::vector<Vec3f> straight = newRoots();
    ASSERT_TRUE(g.host->undo());
    EXPECT_NEAR(BrushToolSettings::kCloneSpinPerPixel * 360.0f, 3.14159265f, 1e-5f);  // half a turn over 360 pixels
    tool.press(*g.host, view, sx + dx, sy + dy, 1.0f, 0);
    tool.drag(*g.host, view, sx + dx, sy + dy + 40.0f, 1.0f);   // up and down: no spin
    tool.release(*g.host, view);
    const std::vector<Vec3f> still = newRoots();
    ASSERT_EQ(still.size(), straight.size());
    for (std::size_t i = 0; i < still.size(); ++i) EXPECT_NEAR((still[i] - straight[i]).length(), 0.0f, 1e-5f);
    ASSERT_TRUE(g.host->undo());
    tool.press(*g.host, view, sx + dx, sy + dy, 1.0f, 0);
    tool.drag(*g.host, view, sx + dx + 90.0f, sy + dy, 1.0f);   // 90 pixels right: 45 degrees
    tool.release(*g.host, view);
    const std::vector<Vec3f> spun = newRoots();
    ASSERT_EQ(spun.size(), straight.size());
    float moved = 0.0f;
    for (std::size_t i = 0; i < spun.size(); ++i) moved = std::max(moved, (spun[i] - straight[i]).length());
    if (captured > 1) EXPECT_GT(moved, 1e-3f);
    ASSERT_TRUE(g.host->undo());
    // Pick Source arms a capture: the next plain press captures instead of setting down.
    tool.clearClip();
    tool.armCapture(true);
    tool.press(*g.host, view, sx, sy, 1.0f, 0);
    tool.release(*g.host, view);
    EXPECT_FALSE(tool.captureArmed());
    EXPECT_EQ(tool.clip().guides.size(), captured);
    EXPECT_EQ(g.session->hierarchy()->guides().size(), before);
    // The source is let go: Ctrl+click off the scalp (the view's corner), Reset, another tool.
    tool.press(*g.host, view, 2.0f, 2.0f, 1.0f, kStrokeCtrl);
    tool.release(*g.host, view);
    EXPECT_TRUE(tool.clip().empty());
    tool.press(*g.host, view, sx, sy, 1.0f, kStrokeCtrl);
    tool.release(*g.host, view);
    ASSERT_FALSE(tool.clip().empty());
    tool.armCapture(true);
    tool.clearClip();
    EXPECT_TRUE(tool.clip().empty());
    EXPECT_FALSE(tool.captureArmed());
    tool.press(*g.host, view, sx, sy, 1.0f, kStrokeCtrl);
    tool.release(*g.host, view);
    ASSERT_FALSE(tool.clip().empty());
    tool.settings.setMode("comb");
    tool.affectedLines(*g.host, view, sx, sy);  // (hovering with the other tool)
    EXPECT_TRUE(tool.clip().empty());
    tool.settings.setMode("clone");
    tool.press(*g.host, view, sx, sy, 1.0f, 0);  // nothing to set down: a new capture is needed
    EXPECT_EQ(tool.release(*g.host, view), StrokeRelease::None);
    EXPECT_EQ(g.session->hierarchy()->guides().size(), before);
}

TEST(Stroke, CloneLeavesFrozenGuidesAndReplaces) {
    Groom g(30, 2);
    const std::shared_ptr<const GuideHierarchy> h0 = g.session->hierarchy();
    const std::size_t before = h0->guides().size();
    std::vector<GuideId> primaries;
    for (const HierarchyGuide& guide : h0->guides()) {
        if (!guide.isChild()) primaries.push_back(guide.id);
    }
    const Vec3f from = h0->guide(primaries[0])->points.front();
    BrushToolSettings s;
    s.setMode("clone");
    s.brush.level = 0;
    s.brush.radius = 0.4f;
    std::size_t inside = 0;
    for (const GuideId id : primaries) {
        if ((h0->guide(id)->points.front() - from).length() <= 0.4f) ++inside;
    }
    ASSERT_GT(inside, 0u);
    // Set down on itself, added: every guide rooted there doubled, with its children.
    EXPECT_EQ(scriptedStroke(*g.host, s, {from, from}), 0u);
    EXPECT_EQ(g.session->hierarchy()->guides().size(), before + inside * 3);
    ASSERT_TRUE(g.host->undo());
    // Replacing: the guides there go first, so the count holds.
    s.cloneReplace = true;
    scriptedStroke(*g.host, s, {from, from});
    EXPECT_EQ(g.session->hierarchy()->guides().size(), before);
    ASSERT_TRUE(g.host->undo());
    // Frozen guides are neither copied nor replaced (selecting the others freezes them).
    std::vector<GuideId> others;
    for (const GuideId id : primaries) {
        if ((h0->guide(id)->points.front() - from).length() > 0.4f) others.push_back(id);
    }
    g.host->paintSelection(others, true);
    EXPECT_THROW(scriptedStroke(*g.host, s, {from, from}), std::invalid_argument);
}

TEST(Stroke, PlaceHoverMatchesNeighborsAndMirrorWithoutEditing) {
    for (const int axis : {-1, 0}) {
        Groom groom(24);
        const ToolView view = frontView();
        BrushTool tool;
        tool.settings.setMode("place");
        tool.settings.place.matchNeighbors = true;
        tool.settings.brush.mirrorAxis = axis;
        const auto before = groom.session->authoredHierarchy()->guides().size();
        float x = 0, y = 0;
        view.project(Vec3f(0.2f, 0.6f, 0.77f).normalized(), x, y);
        x = std::round(x);
        y = std::round(y);
        const auto preview = tool.affectedLines(*groom.host, view, x, y);
        ASSERT_EQ(preview.size(), axis < 0 ? 1u : 2u);
        ASSERT_EQ(groom.session->authoredHierarchy()->guides().size(), before);
        ASSERT_TRUE(tool.stroke(*groom.host, view, {{x, y}}));
        const auto placed = groom.session->authoredHierarchy();
        ASSERT_EQ(placed->guides().size(), before + preview.size());
        for (std::size_t i = 0; i < preview.size(); ++i) {
            const auto& points = placed->guides()[before + i].points;
            ASSERT_EQ(points.size(), preview[i].size());
            for (std::size_t j = 0; j < points.size(); ++j) EXPECT_LT((points[j] - preview[i][j]).length(), 1e-6f);
        }
    }
}

TEST(Stroke, PlaceDrawPartAndFlowTools) {
    Groom g(10);
    const ToolView view = frontView();
    BrushTool tool;
    const std::size_t guides = g.session->authoredHierarchy()->guides().size();
    tool.settings.setMode("place");
    tool.settings.place.matchNeighbors = false;
    float x = 0, y = 0;
    view.project(Vec3f(0.2f, 0.6f, 0.77f).normalized(), x, y);
    EXPECT_TRUE(tool.affectedLines(*g.host, view, -1000, -1000).empty());
    const auto ghost = tool.affectedLines(*g.host, view, std::round(x), std::round(y));
    ASSERT_EQ(ghost.size(), 1u);
    EXPECT_EQ(g.session->authoredHierarchy()->guides().size(), guides);
    ASSERT_TRUE(tool.stroke(*g.host, view, {{std::round(x), std::round(y)}}));
    EXPECT_EQ(g.session->authoredHierarchy()->guides().size(), guides + 1);
    const auto placed = g.session->authoredHierarchy()->guides().back().points;
    ASSERT_EQ(ghost.front().size(), placed.size());
    for (std::size_t i = 0; i < placed.size(); ++i) EXPECT_LT((placed[i] - ghost.front()[i]).length(), 1e-6f);
    // A part drawn across the scalp, erased again with Ctrl.
    tool.settings.setMode("part");
    tool.settings.partName = "crown";
    const auto across = screenLine(view, Vec3f(-0.4f, 0.85f, 0.35f).normalized(), Vec3f(0.4f, 0.85f, 0.35f).normalized(), 21);
    tool.stroke(*g.host, view, across);
    PartSet parts = PartSet::fromJson(g.session->data().partsJson);
    ASSERT_EQ(parts.parts.size(), 1u);
    EXPECT_EQ(parts.parts[0].name, "crown");
    float mx = 0, my = 0;
    view.project(Vec3f(0.0f, 0.85f, 0.35f).normalized(), mx, my);
    tool.stroke(*g.host, view, {{std::round(mx), std::round(my) - 30}, {std::round(mx), std::round(my) + 30}}, 1.0f, kStrokeCtrl);
    EXPECT_TRUE(PartSet::fromJson(g.session->data().partsJson).empty());
    g.host->undo();
    EXPECT_EQ(PartSet::fromJson(g.session->data().partsJson).parts.size(), 1u);
    // Flow: one line of arrows along the stroke.
    tool.settings.setMode("flow");
    tool.settings.screenRadius = 100.0f;
    tool.stroke(*g.host, view, screenLine(view, Vec3f(-0.5f, 0.8f, 0.5f).normalized(), Vec3f(0.4f, 0.8f, 0.5f).normalized(), 16));
    const FlowSet flow = FlowSet::fromJson(g.session->data().flowJson);
    ASSERT_GT(flow.pins.size(), 2u);
    for (std::size_t i = 0; i < flow.pins.size(); ++i) EXPECT_EQ(flow.pins[i].seq, static_cast<int>(i));
    // Issue #112: the graph had no Flow node: the stroke made one (after its Interpolate) in the
    // same undo step, so the strands follow the arrows at once.
    EXPECT_FALSE(firstNodeOfType(g.session->data().graphJson, "Flow").empty()) << "no Flow node made by the flow stroke";
    g.host->undo();
    EXPECT_TRUE(firstNodeOfType(g.session->data().graphJson, "Flow").empty());
    EXPECT_TRUE(FlowSet::fromJson(g.session->data().flowJson).pins.empty());
    // Draw: a guide shaped like the stroke.
    tool.settings.setMode("draw");
    tool.settings.place.segments = 8;
    const std::size_t before = g.session->authoredHierarchy()->guides().size();
    view.project(Vec3f(0.0f, 0.6f, 0.8f).normalized(), x, y);
    std::vector<std::array<float, 2>> up;
    for (int k = 0; k < 20; ++k) up.push_back({std::round(x) + 3 * k, std::round(y) + 6 * k});
    ASSERT_TRUE(tool.stroke(*g.host, view, up));
    EXPECT_EQ(g.session->authoredHierarchy()->guides().size(), before + 1);
}

TEST(Stroke, VertexMapPaintedFromScreenAndWorldPoints) {
    Groom g(4, 0, R"({"crown": {"kind": "vertices", "values": []}})");
    const ToolView view = frontView();
    BrushTool tool;
    tool.settings.setMode("paint");
    tool.settings.paintKind = "vertices";
    tool.settings.brush.attribute = "crown";
    tool.settings.brush.value = 1.0f;
    tool.settings.screenRadius = 60.0f;
    ASSERT_TRUE(tool.stroke(*g.host, view, screenLine(view, Vec3f(-0.2f, 0.9f, 0.5f).normalized(), Vec3f(0.2f, 0.9f, 0.5f).normalized(), 8)));
    const ScalpMaps maps = ScalpMaps::fromJson(g.host->edits().back().text(StrokeField::ScalpMaps).after);
    const std::vector<float>& values = maps.maps.at("crown").values;
    ASSERT_EQ(values.size(), g.scalp->pointCount());
    EXPECT_GT(*std::max_element(values.begin(), values.end()), 0.5f);
    EXPECT_EQ(*std::min_element(values.begin(), values.end()), 0.0f);
    EXPECT_EQ(g.session->scalpMaps().maps.at("crown").values, values);
    // Scripted: dabs a quarter radius apart along the points, the same code as paintMapStroke.
    BrushToolSettings s;
    s.setMode("paint");
    s.paintKind = "vertices";
    s.brush.attribute = "crown";
    s.brush.value = 0.25f;
    s.brush.radius = 0.3f;
    s.brush.mirrorAxis = 0;
    const std::vector<Vec3f> path{{0.3f, 0.8f, 0.5f}, {0.5f, 0.6f, 0.6f}};
    std::vector<float> expected = values;
    MapCanvas canvas;
    canvas.vertices = &expected;
    const std::size_t changed = paintMapStroke(canvas, *g.scalp, MapDab::of(s, s.brush, kGrayMap, false, 1.0f), path, 0.3f);
    EXPECT_EQ(scriptedStroke(*g.host, s, path), changed);
    EXPECT_EQ(g.session->scalpMaps().maps.at("crown").values, ScalpMaps::fromJson(withVertexMap({}, "crown", expected, 1).toJson()).maps.at("crown").values);
    ASSERT_TRUE(g.host->undo());
    EXPECT_EQ(g.session->scalpMaps().maps.at("crown").values, values);
}

TEST(Stroke, TextureMapStrokeUndoesByTiles) {
    Groom g(4, 0, R"({"tint": {"kind": "texture", "texture": "tint.png", "channels": 4}})");
    auto paint = std::make_shared<TexturePaint>(*g.scalp, 128, 128, PaintColor{0.0f, 0.0f, 0.0f, 1.0f});
    g.host->setTexturePaint("tint", paint);
    const std::vector<float> blank = paint->values();
    const ToolView view = frontView();
    BrushTool tool;
    tool.settings.setMode("paint");
    tool.settings.paintKind = "texture";
    tool.settings.brush.attribute = "tint";
    tool.settings.paintColor = {0.0f, 0.0f, 1.0f, 1.0f};
    tool.settings.paintChannels = channelMask("b");
    tool.settings.screenRadius = 60.0f;
    ASSERT_TRUE(tool.stroke(*g.host, view, screenLine(view, Vec3f(-0.2f, 0.9f, 0.5f).normalized(), Vec3f(0.2f, 0.9f, 0.5f).normalized(), 8)));
    const StrokeEdit& edit = g.host->edits().back();
    EXPECT_EQ(edit.textureMap, "tint");
    EXPECT_FALSE(edit.texture.empty());
    EXPECT_FALSE(paint->editing());
    const std::vector<float> painted = paint->values();
    ASSERT_NE(painted, blank);
    for (std::size_t i = 0; i < painted.size(); i += 4) {
        EXPECT_EQ(painted[i], 0.0f);  // red untouched
    }
    g.host->undo();
    EXPECT_EQ(paint->values(), blank);
    g.host->redo();
    EXPECT_EQ(paint->values(), painted);
    // A map without a paint is refused with a warning, nothing committed.
    tool.settings.brush.attribute = "missing";
    EXPECT_FALSE(tool.stroke(*g.host, view, {{400, 600}}));
    ASSERT_FALSE(g.host->warnings().empty());
    EXPECT_NE(g.host->warnings().back().find("GroomLab paint:"), std::string::npos);
}

TEST(GuidePicking, LassoBoundsAndClicks) {
    const auto scalp = sphereWithUVs();
    const GuideHierarchy h = groomOn(*scalp, 60, 3);
    const ViewProjection view(test::lookAtProjection({0, 1.2f, 4}, {0, 0.6f, 0}, 40.0, 1.25), 1000, 800);
    const ViewProjector project = pixelProjector(view);
    const std::vector<GuideId> all = guidesAt(h, -1);
    Rng rng(9);
    for (int k = 0; k < 20; ++k) {
        std::vector<std::array<float, 2>> lasso;
        const float cx = rng.uniform(100, 900), cy = rng.uniform(100, 700), r = rng.uniform(20, 300);
        for (int i = 0; i < 9; ++i) {
            const float a = 6.2831853f * i / 9 + rng.uniform(0, 0.3f);
            lasso.push_back({cx + r * std::cos(a) * rng.uniform(0.5f, 1), cy + r * std::sin(a)});
        }
        for (const bool roots : {false, true}) {
            EXPECT_EQ(pickGuides(h, all, project, lasso, roots, 12.0f, &view), guidesInLasso(h, all, project, lasso, roots));
        }
    }
    // A click picks the guide with the nearest point within the pixels.
    const HierarchyGuide& g = h.guides()[7];
    std::array<float, 2> at{};
    ASSERT_TRUE(project(g.points.back(), &at));
    EXPECT_EQ(pickGuides(h, all, project, {{at[0] + 1, at[1]}}, false, 12.0f), std::vector<GuideId>{g.id});
    EXPECT_TRUE(pickGuides(h, all, project, {{-500, -500}}, false, 12.0f).empty());
    // Hidden groups are not candidates.
    EXPECT_EQ(guidesAt(h, -1, "", {"children"}), guidesAt(h, 0));
}

TEST(GuidePicking, OnlyWhatTheViewShows) {
    // A guide on the front of the head and one on its back, seen from the front: through
    // visibleProjector a lasso over the whole view (or a click on the back guide's root) picks
    // only the front one; the scalp hides the other.
    const auto scalp = sphereWithUVs();
    GuideHierarchy h;
    const GroupId g = h.addGroup("primary");
    for (const Vec3f& n : {Vec3f(0.0f, 0.5f, 1.0f).normalized(), Vec3f(0.0f, 0.5f, -1.0f).normalized()}) {
        std::vector<Vec3f> pts;
        for (int k = 0; k <= 6; ++k) pts.push_back(n * (1.0f + 0.04f * static_cast<float>(k)));
        h.addGuide(g, pts);
    }
    h.evaluate(scalp.get());
    const GuideId front = h.guides()[0].id, back = h.guides()[1].id;
    const std::array<double, 16> matrix = test::lookAtProjection({0, 1.2f, 4}, {0, 0.6f, 0}, 40.0, 1.0);
    const ViewProjection view(matrix, 800, 800);
    const ToolView tool = ToolView::fromMatrix(matrix, 800, 800);
    const std::vector<std::array<float, 2>> everything{{1, 1}, {799, 1}, {799, 799}, {1, 799}};
    const std::vector<GuideId> all = guidesAt(h, -1);
    EXPECT_EQ(pickGuides(h, all, pixelProjector(view), everything, false, 12.0f), (std::vector<GuideId>{front, back}));
    const ViewProjector visible = visibleProjector(pixelProjector(view), scalpVisibility(scalp, tool));
    EXPECT_EQ(pickGuides(h, all, visible, everything, false, 12.0f, &view), std::vector<GuideId>{front});
    std::array<float, 2> at{};
    ASSERT_TRUE(pixelProjector(view)(h.guides()[1].points.front(), &at));
    EXPECT_TRUE(pickGuides(h, {back}, visible, {at}, false, 12.0f).empty()) << "a click on the hidden guide picks nothing";
    EXPECT_EQ(visibleProjector(pixelProjector(view), nullptr)(h.guides()[1].points.front(), &at), true) << "no scalp: as before";
}

TEST(GuidePicking, SelectionModes) {
    const std::vector<GuideId> selected{4, 2, 9}, picked{9, 7, 7, 1};
    EXPECT_EQ(combineSelection(selected, picked, SelectMode::Replace), picked);
    EXPECT_EQ(combineSelection(selected, picked, SelectMode::Add), (std::vector<GuideId>{4, 2, 9, 7, 1}));
    EXPECT_EQ(combineSelection(selected, picked, SelectMode::Deselect), (std::vector<GuideId>{4, 2}));
    // Toggle: each picked guide in turn (7 twice: in, then out again).
    EXPECT_EQ(combineSelection(selected, picked, SelectMode::Toggle), (std::vector<GuideId>{4, 2, 1}));
    EXPECT_EQ(selectModeFromName("toggle"), SelectMode::Toggle);
    EXPECT_THROW(selectModeFromName("xor"), std::invalid_argument);
}

TEST(GuidePicking, MirrorSelectionAsAScanWouldPick) {
    const auto scalp = sphereWithUVs();
    GuideHierarchy h = groomOn(*scalp, 40, 2);
    // Twins: two guides at the same root (equally near any target).
    const GroupId primary = h.findGroup("primary");
    const HierarchyGuide first = h.guides().front();
    h.addGuide(primary, first.points);
    h.addGuide(primary, first.points);
    h.evaluate(scalp.get());
    auto scan = [&](const std::vector<GuideId>& selected, int axis, float center, float tolerance) {
        std::vector<GuideId> out;
        for (const GuideId id : selected) {
            const HierarchyGuide* g = h.guide(id);
            if (!g || g->points.empty()) continue;
            const Vec3f target = mirrorPoint(g->points.front(), axis, center);
            GuideId best = kNoGuide;
            float bestDist = tolerance;
            for (const HierarchyGuide& other : h.guides()) {
                if (other.group != g->group || other.points.empty()) continue;
                const float d = (other.points.front() - target).length();
                if (d <= bestDist) {
                    bestDist = d;
                    best = other.id;
                }
            }
            if (best != kNoGuide && std::find(out.begin(), out.end(), best) == out.end()) out.push_back(best);
        }
        return out;
    };
    const std::vector<GuideId> all = guidesAt(h, -1);
    for (const int axis : {0, 1, 2}) {
        for (const float tolerance : {1e30f, 0.2f, 0.0f}) {
            EXPECT_EQ(mirrorSelection(h, all, axis, 0.0f, tolerance), scan(all, axis, 0.0f, tolerance));
        }
    }
    // Mirrored onto itself (center through the twins' root): the last twin, as the scan picks.
    const float center = first.points.front().x;
    EXPECT_EQ(mirrorSelection(h, {first.id}, 0, center, 1e30f), scan({first.id}, 0, center, 1e30f));
}

// ---- Brush alphas ------------------------------------------------------------------------------

// A sphere fine enough for an alpha's pattern in a vertex map ("crown"), four guides on it.
struct FineGroom {
    MeshPtr scalp = sphereWithUVs(96, 192);
    std::unique_ptr<GroomSession> session;
    std::unique_ptr<SessionStrokeHost> host;
    FineGroom() {
        GroomData data;
        data.scalp = scalp;
        data.hierarchyJson = groomOn(*scalp, 4, 0).toJson();
        session = std::make_unique<GroomSession>(std::move(data));
        session->setScalpMapsJson(R"({"crown": {"kind": "vertices", "values": []}})");
        host = std::make_unique<SessionStrokeHost>(*session);
    }
    std::vector<float> crown() const { return session->scalpMaps().maps.at("crown").values; }
};

// An alpha `size` square, each texel `f(u, v)` (u, v in -1..1 at its center, v up).
template <typename F>
BrushAlphaPtr alphaOf(int size, F f) {
    std::vector<float> values;
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const float u = (x + 0.5f) / size * 2.0f - 1.0f, v = 1.0f - (y + 0.5f) / size * 2.0f;
            values.push_back(f(u, v));
        }
    }
    return std::make_shared<const BrushAlpha>(size, size, std::move(values));
}

void alphaPaint(BrushTool& tool, const BrushAlphaPtr& alpha, float radius) {
    tool.settings.setMode("paint");
    tool.settings.paintKind = "vertices";
    tool.settings.brush.attribute = "crown";
    tool.settings.brush.value = 1.0f;
    tool.settings.brush.strength = 1.0f;
    tool.settings.setHardness(1.0f);  // full strength to the edge: the alpha alone shapes the dab
    tool.settings.screenRadius = radius;
    tool.settings.alpha = alpha;
}

TEST(Stroke, AlphaShapesTheDab) {
    // White on the left half: a click paints left of the cursor only; turned half a turn, right
    // of it. Along the stroke, a click alone stamps on release.
    const ToolView view = frontView();
    const BrushAlphaPtr left = alphaOf(64, [](float u, float) { return u < 0.0f ? 1.0f : 0.0f; });
    float cx = 0, cy = 0;
    view.project(Vec3f(0.0f, 0.6f, 0.8f).normalized(), cx, cy);
    for (const char* rotation : {"fixed", "turned", "stroke"}) {
        SCOPED_TRACE(rotation);
        FineGroom g;
        BrushTool tool;
        alphaPaint(tool, left, 80.0f);
        if (std::string(rotation) == "turned") tool.settings.alphaAngle = 180.0f;
        if (std::string(rotation) == "stroke") tool.settings.setAlphaRotation("stroke");
        ASSERT_TRUE(tool.settings.stampsAlpha());
        ASSERT_TRUE(tool.stroke(*g.host, view, {{std::round(cx), std::round(cy)}}));
        const std::vector<float> crown = g.crown();
        const bool flipped = std::string(rotation) == "turned";
        std::size_t painted = 0, wrongSide = 0;
        for (std::size_t v = 0; v < crown.size(); ++v) {
            if (crown[v] <= 0.01f) continue;
            float px = 0, py = 0;
            view.project(g.scalp->points()[v], px, py);
            ++painted;
            if (flipped ? px < std::round(cx) - 3.0f : px > std::round(cx) + 3.0f) ++wrongSide;
        }
        EXPECT_GT(painted, 20u);
        EXPECT_EQ(wrongSide, 0u);
    }
    // Shift+drag smoothing and guide maps take no alpha.
    BrushTool tool;
    alphaPaint(tool, left, 80.0f);
    tool.settings.paintKind = "guides";
    EXPECT_FALSE(tool.settings.stampsAlpha());
}

TEST(Stroke, AlphaDabsAreSpacedAlongTheStroke) {
    // A dot alpha, dabs 1.5 diameters apart: separate spots, nothing between them; without the
    // alpha the stroke paints all along.
    const ToolView view = frontView();
    const BrushAlphaPtr dot = alphaOf(64, [](float u, float v) { return u * u + v * v < 0.25f ? 1.0f : 0.0f; });
    const std::vector<std::array<float, 2>> line =
        screenLine(view, Vec3f(-0.35f, 0.6f, 0.75f).normalized(), Vec3f(0.35f, 0.6f, 0.75f).normalized(), 40);
    const float radius = 40.0f, step = 1.5f * 2.0f * radius;
    const float dx = line.back()[0] - line.front()[0], dy = line.back()[1] - line.front()[1];
    ASSERT_GT(std::hypot(dx, dy), step + radius);
    const float ux = dx / std::hypot(dx, dy), uy = dy / std::hypot(dx, dy);
    // The most painted within `within` pixels of the point `along` pixels down the line.
    const auto most = [&](const FineGroom& g, float along, float within) {
        const float sx = line.front()[0] + ux * along, sy = line.front()[1] + uy * along;
        const std::vector<float> crown = g.crown();
        float m = 0.0f;
        for (std::size_t v = 0; v < crown.size(); ++v) {
            const Vec3f& p = g.scalp->points()[v];
            float px = 0, py = 0;
            if (p.z < 0.0f || !view.project(p, px, py) || std::hypot(px - sx, py - sy) > within) continue;
            m = std::max(m, crown[v]);
        }
        return m;
    };
    FineGroom spaced;
    BrushTool tool;
    alphaPaint(tool, dot, radius);
    tool.settings.setAlphaSpacing(1.5f);
    ASSERT_TRUE(tool.stroke(*spaced.host, view, line));
    EXPECT_GT(most(spaced, 0.0f, 12.0f), 0.5f);   // the first dab
    EXPECT_GT(most(spaced, step, 12.0f), 0.5f);   // the second, a step on
    EXPECT_EQ(most(spaced, 0.5f * step, 20.0f), 0.0f);  // nothing between
    FineGroom plain;
    BrushTool round;
    alphaPaint(round, nullptr, radius);
    ASSERT_TRUE(round.stroke(*plain.host, view, line));
    EXPECT_GT(most(plain, 0.5f * step, 20.0f), 0.5f);
}

TEST(Stroke, AlphaIsMirroredWithSymmetry) {
    // The left half (toward the head's middle, painting right of it): the mirrored dab paints
    // toward the middle too, the alpha mirrored rather than a round spot.
    const ToolView view = frontView();
    const BrushAlphaPtr left = alphaOf(64, [](float u, float) { return u < 0.0f ? 1.0f : 0.0f; });
    const Vec3f at = Vec3f(0.4f, 0.6f, 0.7f).normalized();
    float cx = 0, cy = 0;
    view.project(at, cx, cy);
    FineGroom g;
    BrushTool tool;
    alphaPaint(tool, left, 70.0f);
    tool.settings.setSymmetry("x");
    ASSERT_TRUE(tool.stroke(*g.host, view, {{std::round(cx), std::round(cy)}}));
    const std::vector<float> crown = g.crown();
    std::size_t mirrored = 0, outward = 0;
    for (std::size_t v = 0; v < crown.size(); ++v) {
        const Vec3f& p = g.scalp->points()[v];
        if (crown[v] <= 0.01f || p.x >= 0.0f) continue;
        ++mirrored;
        if (p.x < -at.x - 0.04f) ++outward;
    }
    EXPECT_GT(mirrored, 20u);
    EXPECT_EQ(outward, 0u);
}

// The Length Keys tool: a click adds a key (at the field's scale there: nothing changes), a key
// dragged up scales up the guides round it in the preview, Apply commits them with the keys back at
// x1 (one undo step), Cancel drops an edit, a left drag moves a key, Ctrl+click deletes one.
TEST(LengthKeyTool, KeysPreviewApplyAndCancel) {
    Groom g(60);
    const ToolView view = frontView();
    BrushTool tool;
    tool.settings.setMode("lengths");
    EXPECT_EQ(tool.settings.modeName(), "lengths");
    tool.settings.screenRadius = 120.0f;
    const std::string before = g.guides();
    auto lengths = [&]() {
        std::map<GuideId, float> out;
        for (const HierarchyGuide& h : g.host->authoredHierarchy()->guides()) out[h.id] = arcLength(h.points);
        return out;
    };
    const std::map<GuideId, float> start = lengths();
    ASSERT_EQ(start.size(), 60u);
    float x = 0, y = 0;
    ASSERT_TRUE(view.project(Vec3f(0.0f, 0.45f, 0.89f).normalized(), x, y));
    tool.press(*g.host, view, x, y, 1.0f, 0);
    EXPECT_EQ(tool.release(*g.host, view), StrokeRelease::Stroke);
    LengthKeyTool& lk = tool.lengths();
    ASSERT_EQ(lk.keys(*g.host).keys.size(), 1u);
    EXPECT_EQ(lk.keys(*g.host).keys[0].scale, 1.0f);  // the first: a hold
    const float guide = lk.keyLength(*g.host, tool.settings, 0);  // the guide nearest it (about 0.6 to 0.7)
    EXPECT_GT(guide, 0.5f);
    EXPECT_LT(guide, 0.9f);
    EXPECT_TRUE(lk.edited());
    EXPECT_EQ(g.guides(), before);  // previewed, not applied
    // A hold on the other side, then the adjusting button dragged up a doubling's worth on the
    // first key: x2, and the length it gives its guide twice as long.
    float hx = 0, hy = 0;
    ASSERT_TRUE(view.project(Vec3f(0.6f, 0.45f, 0.66f).normalized(), hx, hy));
    tool.press(*g.host, view, hx, hy, 1.0f, 0);
    tool.release(*g.host, view);
    ASSERT_EQ(lk.keys(*g.host).keys.size(), 2u);
    EXPECT_EQ(lk.keys(*g.host).keys[1].scale, 1.0f);  // the field there was x1
    tool.press(*g.host, view, x, y, 1.0f, kStrokeAdjust);
    tool.drag(*g.host, view, x, y + LengthKeyTool::kPixelsPerDoubling, 1.0f);
    tool.release(*g.host, view);
    EXPECT_EQ(lk.activeKey(), 0);
    EXPECT_NEAR(lk.keys(*g.host).keys[0].scale, 2.0f, 1e-4f);
    EXPECT_NEAR(lk.keyLength(*g.host, tool.settings, 0), 2.0f * guide, 1e-4f);
    // A key placed between them takes the field's scale there: between x1 and x2.
    tool.press(*g.host, view, 0.5f * (x + hx), 0.5f * (y + hy), 1.0f, 0);
    tool.release(*g.host, view);
    ASSERT_EQ(lk.keys(*g.host).keys.size(), 3u);
    EXPECT_GT(lk.keys(*g.host).keys[2].scale, 1.05f);
    EXPECT_LT(lk.keys(*g.host).keys[2].scale, 1.95f);
    lk.deleteKey(*g.host, tool.settings);  // (the active one: just placed)
    ASSERT_EQ(lk.keys(*g.host).keys.size(), 2u);
    ASSERT_TRUE(lk.apply(*g.host, tool.settings));
    EXPECT_FALSE(lk.edited());
    const std::map<GuideId, float> applied = lengths();
    std::size_t longer = 0, shorter = 0;
    for (const auto& [id, length] : start) {
        const float now = applied.at(id);
        if (now > length * 1.05f) ++longer;
        else if (now < length * (1.0f - 1e-5f)) ++shorter;
    }
    EXPECT_GT(longer, 0u);
    EXPECT_EQ(shorter, 0u);
    // Saved with them, back at x1 (applying again changes nothing).
    const LengthKeySet& saved = g.host->authoredHierarchy()->lengthKeys();
    ASSERT_EQ(saved.keys.size(), 2u);
    EXPECT_FALSE(saved.scaled());
    EXPECT_EQ(lk.keys(*g.host).keys[0].scale, 1.0f);
    EXPECT_FALSE(lk.apply(*g.host, tool.settings));  // nothing more to apply
    // Cancel: an edit dropped, the stored keys back.
    lk.select(*g.host, 0);
    lk.setKeyScale(*g.host, tool.settings, 0.5f);
    EXPECT_TRUE(lk.edited());
    lk.cancel(*g.host);
    EXPECT_FALSE(lk.edited());
    EXPECT_EQ(lk.keys(*g.host).keys[0].scale, 1.0f);
    // A length typed: the scale that gives the guide nearest the key that length.
    lk.setKeyLength(*g.host, tool.settings, 3.0f * lk.keyLength(*g.host, tool.settings, 0));
    EXPECT_NEAR(lk.keys(*g.host).keys[0].scale, 3.0f, 1e-4f);
    lk.cancel(*g.host);
    // One undo step: the guides as they were (the tool reads the stored keys again: none).
    ASSERT_TRUE(g.host->undo());
    EXPECT_EQ(g.guides(), before);
    EXPECT_TRUE(lk.keys(*g.host).empty());
    // A left drag on a key moves it, its scale kept; Ctrl+click deletes it.
    tool.press(*g.host, view, x, y, 1.0f, 0);
    tool.release(*g.host, view);
    lk.setKeyScale(*g.host, tool.settings, 1.5f);
    const Vec3f wasAt = lk.keys(*g.host).keys[0].point;
    tool.press(*g.host, view, x, y, 1.0f, 0);
    tool.drag(*g.host, view, x, y + 25.0f, 1.0f);
    tool.release(*g.host, view);
    ASSERT_EQ(lk.keys(*g.host).keys.size(), 1u);
    EXPECT_GT((lk.keys(*g.host).keys[0].point - wasAt).length(), 0.01f);
    EXPECT_EQ(lk.keys(*g.host).keys[0].scale, 1.5f);
    float mx = 0, my = 0;
    ASSERT_TRUE(view.project(lk.keys(*g.host).keys[0].point, mx, my));
    tool.press(*g.host, view, mx, my, 1.0f, kStrokeCtrl);
    tool.release(*g.host, view);
    EXPECT_TRUE(lk.keys(*g.host).empty());
    // Symmetry on: the mirrored keys drawn too, across x = 0, marked so.
    tool.press(*g.host, view, x - 60.0f, y, 1.0f, 0);
    tool.release(*g.host, view);
    const LengthKeyTool::Overlay overlay = lk.overlay(*g.host, tool.settings);
    ASSERT_EQ(overlay.keys.size(), 1u);
    EXPECT_TRUE(overlay.keys[0].active);
    tool.settings.setSymmetry("x");
    const LengthKeyTool::Overlay both = lk.overlay(*g.host, tool.settings);
    ASSERT_EQ(both.keys.size(), 2u);
    EXPECT_FALSE(both.keys[0].mirror);
    EXPECT_TRUE(both.keys[1].mirror);
    EXPECT_NEAR(both.keys[1].at.x, -both.keys[0].at.x, 0.02f);
    // Topology: each key at its partner spot on the scalp (here a sphere symmetric about x = 0, so
    // where the world plane puts it; a posed scalp: LengthField.TopologySymmetryFollowsAPosedScalp).
    tool.settings.setSymmetry("topology");
    const LengthKeyTool::Overlay partner = lk.overlay(*g.host, tool.settings);
    ASSERT_EQ(partner.keys.size(), 2u);
    EXPECT_TRUE(partner.keys[1].mirror);
    EXPECT_NEAR(partner.keys[1].at.x, -partner.keys[0].at.x, 0.02f);
    EXPECT_NEAR(partner.keys[1].at.y, partner.keys[0].at.y, 0.02f);
    tool.settings.setSymmetry("none");
    lk.clear(*g.host, tool.settings);
    EXPECT_TRUE(lk.keys(*g.host).empty());
}

}  // namespace
}  // namespace groomlab
