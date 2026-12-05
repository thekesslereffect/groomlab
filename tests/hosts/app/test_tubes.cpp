// SPDX-License-Identifier: Apache-2.0
// Groom Tools' Tubes (tube_panel.h, tube_shape_editor.h) and the document's tube edits
// (groom_document.h "Tubes") driven without a window: each edit one undo step, the outline
// editor's mirror and its mouse edits, the panel's shape picker, library and Fill Tubes, the Shape
// brush's Paints chips. Maya's palette.py TubePanel and tube_shape_editor.py are the reference.

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include <QRegularExpression>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QIcon>
#include <QImage>
#include <QResizeEvent>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QToolButton>
#include <QTreeWidget>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include "brush_panel.h"
#include "brush_session.h"
#include "glass.h"
#include "groom_document.h"
#include "card_parts.h"
#include "groom_tools.h"
#include "guides_panel.h"
#include "list_bar.h"
#include "maps_panel.h"
#include "groomlab/brush.h"
#include "groomlab/brush_catalog.h"
#include "groomlab/guide_hierarchy.h"
#include "groomlab/tube.h"
#include "groomlab/root_tubes.h"
#include "camera.h"
#include "param_panel.h"
#include "tube_panel.h"
#include "tube_shape_editor.h"
#include "theme.h"

namespace groomlab::app {
namespace {

using nlohmann::json;

const std::string kSampleGroom = std::string(GROOMLAB_TEST_DATA) + "/strokes/strokes.groom";

void mouse(QWidget* w, QEvent::Type type, const QPointF& at, Qt::MouseButton button = Qt::LeftButton) {
    const Qt::MouseButtons held = type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::MouseButtons(button);
    QMouseEvent event(type, at, w->mapToGlobal(at), type == QEvent::MouseMove ? Qt::NoButton : button, held, Qt::NoModifier);
    QCoreApplication::sendEvent(w, &event);
}

std::vector<GuideId> primaryGuides(GroomDocument& doc, std::size_t count) {
    std::vector<GuideId> out;
    for (const HierarchyGuide& g : doc.session().authoredHierarchy()->guides()) {
        if (!g.isChild() && out.size() < count) out.push_back(g.id);
    }
    return out;
}

const HierarchyGuide& guideOf(GroomDocument& doc, GuideId id) { return *doc.session().authoredHierarchy()->guide(id); }

bool symmetricAboutV(const std::vector<SectionPoint>& points) {
    for (const int mate : tube_editor::partners(points)) {
        if (mate < 0) return false;
    }
    return true;
}

}  // namespace

TEST(AppTubes, DocumentEditsTubesAndTheLibraryEachOneUndoStep) {
    auto doc = GroomDocument::open(kSampleGroom);
    ASSERT_TRUE(doc);
    // No selection, no solo: no targets (the sample has more than one guide).
    EXPECT_EQ(doc->tubeTargets().source, "none");
    const std::vector<GuideId> ids = primaryGuides(*doc, 3);
    ASSERT_EQ(ids.size(), 3u);
    doc->setSelection(ids);
    GroomDocument::TubeTargets targets = doc->tubeTargets();
    EXPECT_EQ(targets.source, "selection");
    EXPECT_EQ(targets.guides, ids);
    EXPECT_EQ(targets.shapes, std::vector<std::string>{"round"});
    ASSERT_TRUE(targets.tube.has_value());
    // The built-ins first, then the library (empty).
    const std::vector<GroomDocument::TubeShapeInfo> shapes = doc->tubeShapes();
    ASSERT_EQ(shapes.size(), tubeShapeNames().size());
    EXPECT_TRUE(shapes.front().builtin);
    EXPECT_GE(shapes.front().points.size(), 3u);

    // A shape, an aspect, a twist: one step each.
    EXPECT_EQ(doc->editTubes(ids, json{{"shape", "ribbon"}}), "");
    EXPECT_EQ(doc->undoText(), "Undo set tube");
    for (const GuideId id : ids) EXPECT_EQ(guideOf(*doc, id).tube.shapeName(), "ribbon");
    EXPECT_EQ(doc->editTubes(ids, json{{"aspect", 0.4}}), "");
    EXPECT_NEAR(guideOf(*doc, ids[0]).tube.aspectAt(0.5f), 0.4f, 1e-5f);
    // Scaled: the widest section doubles, the taper kept.
    const std::vector<float> before = guideOf(*doc, ids[0]).tube.width;
    EXPECT_EQ(doc->scaleTubes(ids, 2.0f), "");
    EXPECT_EQ(doc->undoText(), "Undo scale tube");
    const std::vector<float> after = guideOf(*doc, ids[0]).tube.width;
    ASSERT_EQ(after.size(), before.size());
    for (std::size_t i = 0; i < before.size(); ++i) EXPECT_NEAR(after[i], before[i] * 2.0f, 1e-5f);
    EXPECT_EQ(doc->smoothTubes(ids, "flatness"), "");
    EXPECT_EQ(doc->undoText(), "Undo smooth tube");
    EXPECT_NE(doc->smoothTubes(ids, "colour"), "") << "not a channel";
    EXPECT_EQ(doc->undo(), "");
    EXPECT_EQ(doc->undo(), "");
    EXPECT_EQ(guideOf(*doc, ids[0]).tube.width, before) << "undone";
    EXPECT_NE(doc->editTubes({}, json{{"shape", "blade"}}), "") << "no targets";

    // The library: Edit as Custom (a built-in's copy, the targets taking it, one step).
    bool smooth = true;
    const std::vector<SectionPoint> teardrop = builtinTubeShapePoints(TubeShape::Teardrop, &smooth);
    EXPECT_EQ(doc->addTubeShape("lock 1", teardrop, smooth, {ids[0], ids[1]}), "");
    EXPECT_EQ(doc->undoText(), "Undo tube shape");
    EXPECT_EQ(guideOf(*doc, ids[0]).tube.shapeName(), "lock 1");
    EXPECT_EQ(guideOf(*doc, ids[2]).tube.shapeName(), "ribbon");
    targets = doc->tubeTargets();
    EXPECT_EQ(targets.shapes, (std::vector<std::string>{"lock 1", "ribbon"})) << "mixed";
    EXPECT_NE(doc->addTubeShape("lock 1", teardrop, true), "") << "the name is taken";
    EXPECT_NE(doc->addTubeShape("round", teardrop, true), "") << "a built-in's name";
    const std::vector<GroomDocument::TubeShapeInfo> library = doc->tubeShapes();
    ASSERT_EQ(library.size(), tubeShapeNames().size() + 1);
    EXPECT_FALSE(library.back().builtin);
    EXPECT_EQ(library.back().users, 2u);
    // New points: every guide taking it follows; a shape crossing itself is refused.
    const std::vector<SectionPoint> diamond = {{0.0f, 1.0f}, {-1.0f, 0.0f}, {0.0f, -1.0f}, {1.0f, 0.0f}};
    EXPECT_EQ(doc->setTubeShape("lock 1", &diamond, false), "");
    EXPECT_EQ(doc->undoText(), "Undo edit tube shape");
    EXPECT_FALSE(guideOf(*doc, ids[0]).tube.custom->smooth);
    const std::vector<SectionPoint> bow = {{-1.0f, -1.0f}, {1.0f, 1.0f}, {1.0f, -1.0f}, {-1.0f, 1.0f}};
    EXPECT_NE(doc->setTubeShape("lock 1", &bow, std::nullopt), "") << "crosses itself";
    EXPECT_EQ(doc->setTubeShape("lock 1", nullptr, true), "") << "smooth alone";
    EXPECT_TRUE(guideOf(*doc, ids[0]).tube.custom->smooth);
    // The preview: shown, not stored, no step; any edit ends it.
    const std::string undoBefore = doc->undoText();
    EXPECT_EQ(doc->previewTubeShape("lock 1", teardrop, true), "");
    EXPECT_TRUE(doc->tubePreviewing());
    EXPECT_EQ(doc->undoText(), undoBefore);
    doc->endTubePreview();
    EXPECT_FALSE(doc->tubePreviewing());
    // Renamed (its guides keep it), removed (its guides go round).
    EXPECT_EQ(doc->renameTubeShape("lock 1", "lock A"), "");
    EXPECT_EQ(guideOf(*doc, ids[1]).tube.shapeName(), "lock A");
    EXPECT_NE(doc->renameTubeShape("nope", "x"), "");
    std::size_t users = 0;
    EXPECT_EQ(doc->removeTubeShape("lock A", &users), "");
    EXPECT_EQ(users, 2u);
    EXPECT_EQ(guideOf(*doc, ids[0]).tube.shapeName(), "round");
    EXPECT_EQ(doc->undo(), "");
    EXPECT_EQ(guideOf(*doc, ids[0]).tube.shapeName(), "lock A") << "the removal undone";

    // Soloed guides are the targets without a selection.
    doc->setSelection({});
    EXPECT_EQ(doc->editGuides("solo", [&](GuideHierarchy& h) { soloGuides(h, {ids[2]}); }), "");
    targets = doc->tubeTargets();
    EXPECT_EQ(targets.source, "solo");
    EXPECT_EQ(targets.guides, std::vector<GuideId>{ids[2]});

    // Fill Tubes and Tube Blend: every Interpolate node, one step each.
    const std::optional<GroomDocument::FillTubes> fill = doc->fillTubes();
    ASSERT_TRUE(fill.has_value()) << "the default graph has an Interpolate node";
    EXPECT_EQ(doc->setFillTubes(!fill->fill, std::nullopt), "");
    EXPECT_EQ(doc->undoText(), "Undo fill tubes");
    EXPECT_EQ(doc->fillTubes()->fill, !fill->fill);
    EXPECT_EQ(doc->setFillTubes(std::nullopt, 0.6f), "");
    EXPECT_NEAR(doc->fillTubes()->blend, 0.6f, 1e-6f);
    EXPECT_EQ(doc->setFillTubes(std::nullopt, 7.0f), "");
    EXPECT_NEAR(doc->fillTubes()->blend, 1.0f, 1e-6f) << "clamped";
    EXPECT_EQ(doc->undo(), "");
    EXPECT_EQ(doc->undo(), "");
    EXPECT_EQ(doc->undo(), "");
    EXPECT_EQ(doc->fillTubes()->fill, fill->fill);
}

TEST(AppTubes, OutlineEditorMirrorsAddsRemovesAndDrags) {
    // Mirror: a lopsided outline made symmetric from its right side.
    const std::vector<SectionPoint> lopsided = {{0.0f, 1.0f}, {-0.6f, 0.2f}, {0.0f, -1.0f}, {0.9f, 0.1f}};
    const std::vector<SectionPoint> made = tube_editor::symmetric(lopsided);
    EXPECT_TRUE(symmetricAboutV(made));
    EXPECT_EQ(made.size(), 4u);
    EXPECT_TRUE(std::any_of(made.begin(), made.end(), [](const SectionPoint& p) { return std::fabs(p.u + 0.9f) < 1e-6f; }))
        << "the right point's mirror image";
    const std::vector<int> mates = tube_editor::partners(made);
    for (std::size_t i = 0; i < made.size(); ++i) {
        if (std::fabs(made[i].u) <= tube_editor::kAxis) EXPECT_EQ(mates[i], static_cast<int>(i)) << "on the axis: its own";
    }

    TubeShapeEditor editor;
    editor.resize(220, 190);
    bool smooth = true;
    const std::vector<SectionPoint> round = builtinTubeShapePoints(TubeShape::Round, &smooth);
    // A built-in: read-only, its note said; a press does nothing.
    editor.setShape(round, smooth, false, QStringLiteral("Built in"));
    int commits = 0, drags = 0;
    QObject::connect(&editor, &TubeShapeEditor::committed, [&](const std::vector<SectionPoint>&) { ++commits; });
    QObject::connect(&editor, &TubeShapeEditor::dragged, [&](const std::vector<SectionPoint>&) { ++drags; });
    const QPointF first = editor.toScreen(round[0].u, round[0].v);
    mouse(&editor, QEvent::MouseButtonPress, first);
    mouse(&editor, QEvent::MouseButtonRelease, first);
    EXPECT_EQ(commits, 0);
    EXPECT_FALSE(editor.busy());
    // A library shape: lopsided, mirror on makes it symmetric.
    editor.setShape(lopsided, true, true);
    EXPECT_TRUE(editor.problem().isEmpty()) << editor.problem().toStdString();
    EXPECT_TRUE(editor.setMirror(true));
    EXPECT_TRUE(symmetricAboutV(editor.points()));
    EXPECT_FALSE(editor.setMirror(true)) << "already symmetric";
    // Screen and section coordinates round-trip.
    const SectionPoint back = editor.fromScreen(editor.toScreen(0.5f, -0.25f));
    EXPECT_NEAR(back.u, 0.5f, 1e-4f);
    EXPECT_NEAR(back.v, -0.25f, 1e-4f);
    // Dragging the right point moves its mirror image with it; the release commits once.
    int right = -1;
    for (std::size_t i = 0; i < editor.points().size(); ++i) {
        if (editor.points()[i].u > 0.5f) right = static_cast<int>(i);
    }
    ASSERT_GE(right, 0);
    const QPointF from = editor.toScreen(editor.points()[static_cast<std::size_t>(right)].u, editor.points()[static_cast<std::size_t>(right)].v);
    const QPointF to = editor.toScreen(0.7f, 0.4f);
    mouse(&editor, QEvent::MouseButtonPress, from);
    EXPECT_TRUE(editor.busy());
    mouse(&editor, QEvent::MouseMove, (from + to) / 2.0);
    mouse(&editor, QEvent::MouseMove, to);
    mouse(&editor, QEvent::MouseButtonRelease, to);
    EXPECT_EQ(drags, 2);
    EXPECT_EQ(commits, 1);
    EXPECT_NEAR(editor.points()[static_cast<std::size_t>(right)].u, 0.7f, 0.02f);
    EXPECT_NEAR(editor.points()[static_cast<std::size_t>(right)].v, 0.4f, 0.02f);
    EXPECT_TRUE(symmetricAboutV(editor.points())) << "the mirror image followed";
    // A click on the outline between points adds one (its mirror image too, or one on the axis).
    const std::size_t count = editor.points().size();
    editor.addPoint(0, {0.4f, 0.8f});
    EXPECT_EQ(editor.points().size(), count + 2) << "a point and its mirror image";
    EXPECT_TRUE(symmetricAboutV(editor.points()));
    // Right-click removes a point with its mirror image; three stay at least.
    EXPECT_TRUE(editor.removePoint(1));
    EXPECT_EQ(editor.points().size(), count);
    editor.setMirror(false);
    while (editor.points().size() > 3) EXPECT_TRUE(editor.removePoint(0));
    EXPECT_FALSE(editor.removePoint(0)) << "three stay";
    // A self-crossing outline is said (drawn red), not refused here.
    editor.setShape({{-1.0f, -1.0f}, {1.0f, 1.0f}, {1.0f, -1.0f}, {-1.0f, 1.0f}}, false, true);
    EXPECT_FALSE(editor.problem().isEmpty());
}

TEST(AppTubes, TubesSectionPicksShapesEditsTheLibraryAndFillsTubes) {
    auto doc = GroomDocument::open(kSampleGroom);
    ASSERT_TRUE(doc);
    BrushSession session;
    session.setDocument(doc.get());
    TubePanel panel;
    panel.resize(300, 800);
    panel.setSession(&session);
    int guideEdits = 0;
    QString said;
    QObject::connect(&panel, &TubePanel::guidesEdited, [&] { ++guideEdits; });
    QObject::connect(&panel, &TubePanel::message, [&](const QString& text) { said = text; });
    // No targets: the picker sets what Place and Draw make.
    EXPECT_EQ(panel.source(), "none");
    EXPECT_FALSE(panel.applyButton()->isEnabled());
    panel.pick("blade");
    EXPECT_EQ(guideEdits, 0);
    EXPECT_EQ(json::parse(placementTubeJson(session.settings().place))["shape"], "blade") << "the placement tube";
    EXPECT_FALSE(panel.editor()->editable()) << "a built-in shows read-only";
    EXPECT_FALSE(panel.shapeOptions()->isVisibleTo(&panel)) << "a built-in: no outline options";
    EXPECT_TRUE(panel.duplicateButton()->isEnabled()) << "Duplicate: how a built-in is edited";

    // Targets: the selection; the shape picked goes to them (one step).
    const std::vector<GuideId> ids = primaryGuides(*doc, 2);
    doc->setSelection(ids);
    panel.refresh();
    EXPECT_EQ(panel.source(), "selection");
    EXPECT_EQ(panel.choice(), "round") << "the choice follows the targets";
    EXPECT_TRUE(panel.targetsLabel()->text().startsWith(QStringLiteral("2 guides selected")));
    EXPECT_TRUE(panel.widthSlider()->toolTip().contains(QStringLiteral("2 guides selected"))) << "what the fields change: their tips";
    panel.pick("ribbon");
    EXPECT_EQ(guideEdits, 1);
    EXPECT_EQ(guideOf(*doc, ids[1]).tube.shapeName(), "ribbon");
    panel.setFlatness(0.5);
    EXPECT_NEAR(guideOf(*doc, ids[0]).tube.aspectAt(0.0f), 0.5f, 1e-5f);
    EXPECT_NEAR(panel.flatnessSlider()->value(), 0.5, 1e-5);
    panel.setTwist(90.0);
    EXPECT_NEAR(guideOf(*doc, ids[0]).tube.twistAt(1.0f), 3.14159265f / 2.0f, 1e-4f);
    const double width = panel.widthSlider()->value();
    ASSERT_GT(width, 0.0);
    panel.setWidth(width * 3.0);
    EXPECT_NEAR(panel.widthSlider()->value(), width * 3.0, width * 1e-3);
    // Smooth: the current channel (the Shape brush's) or all.
    session.settings().brush.tubeChannel = TubeChannel::Flatness;
    panel.smoothTargets();
    EXPECT_EQ(doc->undoText(), "Undo smooth tube");

    // Duplicate on a built-in: a library copy the targets take, editable; Rename in place; Duplicate.
    panel.duplicateButton()->click();
    EXPECT_EQ(panel.choice(), "ribbon 1");
    EXPECT_TRUE(panel.libraryShape("ribbon 1"));
    EXPECT_TRUE(panel.editor()->editable());
    EXPECT_EQ(guideOf(*doc, ids[0]).tube.shapeName(), "ribbon 1");
    EXPECT_TRUE(panel.shapeOptions()->isVisibleTo(&panel)) << "a library shape: Mirror and Smooth";
    EXPECT_TRUE(panel.renameButton()->isEnabled());
    panel.startRename();
    EXPECT_TRUE(panel.renameField()->isVisibleTo(&panel));
    EXPECT_TRUE(panel.busy()) << "a refresh waits while the name is typed";
    panel.renameField()->setText(QStringLiteral("flat lock"));
    panel.finishRename();
    EXPECT_FALSE(panel.renameField()->isVisibleTo(&panel));
    EXPECT_EQ(panel.choice(), "flat lock");
    EXPECT_EQ(guideOf(*doc, ids[0]).tube.shapeName(), "flat lock");
    EXPECT_GE(panel.shapeBox()->findData(QStringLiteral("flat lock")), 0) << "listed in the picker";
    panel.duplicateShape();
    EXPECT_EQ(panel.choice(), "flat lock 1");
    EXPECT_EQ(guideOf(*doc, ids[0]).tube.shapeName(), "flat lock") << "a copy: the guides keep theirs";
    // The editor's edit commits to the library shape (one step); the guides taking it follow.
    panel.pick("flat lock");
    EXPECT_EQ(panel.choice(), "flat lock");
    const std::vector<SectionPoint> diamond = {{0.0f, 1.0f}, {-1.0f, 0.0f}, {0.0f, -1.0f}, {1.0f, 0.0f}};
    panel.editor()->setShape(diamond, false, true);
    emit panel.editor()->committed(panel.editor()->points());
    EXPECT_EQ(doc->undoText(), "Undo edit tube shape");
    EXPECT_FALSE(guideOf(*doc, ids[0]).tube.custom->smooth);
    EXPECT_EQ(guideOf(*doc, ids[0]).tube.custom->points.size(), 4u);
    // Delete: the first click arms (it says how many go round), the second deletes.
    panel.deleteShape();
    EXPECT_TRUE(panel.deleteButton()->text().startsWith(QStringLiteral("Delete? 2")));
    EXPECT_TRUE(panel.libraryShape("flat lock"));
    panel.deleteShape();
    EXPECT_FALSE(panel.libraryShape("flat lock"));
    EXPECT_EQ(panel.deleteButton()->text(), QStringLiteral("Delete"));
    EXPECT_EQ(guideOf(*doc, ids[0]).tube.shapeName(), "round");
    // Mixed: the targets' shapes differ.
    EXPECT_EQ(doc->editTubes({ids[1]}, json{{"shape", "teardrop"}}), "");
    panel.refresh();
    EXPECT_EQ(panel.shapeBox()->currentData().toString(), QString()) << "Mixed";
    // A refused edit is said; nothing changes.
    said.clear();
    panel.renameField()->setText(QStringLiteral("round"));
    panel.pick("flat lock 1");
    panel.startRename();
    panel.renameField()->setText(QStringLiteral("round"));
    panel.finishRename();
    EXPECT_FALSE(said.isEmpty()) << "a built-in's name";
    EXPECT_TRUE(panel.libraryShape("flat lock 1"));

    // Fill Tubes and Tube Blend are not the panel's: the Interpolate node's settings (the Graph
    // Editor's node settings show them).
    EXPECT_EQ(panel.findChild<QWidget*>(QStringLiteral("fillTubes")), nullptr);
    EXPECT_EQ(panel.findChild<QWidget*>(QStringLiteral("tubeBlend")), nullptr);
    ASSERT_TRUE(doc->fillTubes());
    std::string interpolate;
    for (const GroomDocument::NodeInfo& node : doc->nodes()) {
        if (node.type == "Interpolate") interpolate = node.name;
    }
    ASSERT_FALSE(interpolate.empty());
    ASSERT_TRUE(doc->nodeSpec(interpolate));
    std::vector<std::string> params;
    for (const json& p : doc->nodeSpec(interpolate)->value("params", json::array())) params.push_back(p.value("name", std::string()));
    EXPECT_NE(std::find(params.begin(), params.end(), "fillTubes"), params.end());
    EXPECT_NE(std::find(params.begin(), params.end(), "tubeBlend"), params.end());
}

TEST(AppTubes, TheMidAndTipProfilesAndTheirLengths) {
    // Maya's Root, Mid and Tip rows (tube.h's profiles): each picker gives its profile to the
    // targets (one step), each Length its share of the tube; the editor shows the profile picked
    // (an unset one: the root's, read-only); Mixed where the targets differ; a library shape renamed
    // stays on every profile that took it. Shaded and Wireframe: the brush's tubes in the viewport.
    auto doc = GroomDocument::open(kSampleGroom);
    ASSERT_TRUE(doc);
    BrushSession session;
    session.setDocument(doc.get());
    TubePanel panel;
    panel.resize(300, 900);
    panel.setSession(&session);
    const std::vector<GuideId> ids = primaryGuides(*doc, 2);
    doc->setSelection(ids);
    panel.refresh();
    EXPECT_EQ(panel.midChoice(), "") << "unset: Between";
    EXPECT_EQ(panel.tipChoice(), "") << "unset: As root";
    panel.pickProfile(2, "ribbon");
    for (const GuideId id : ids) EXPECT_EQ(guideOf(*doc, id).tube.tipShape ? guideOf(*doc, id).tube.tipShape->name() : "", "ribbon");
    EXPECT_EQ(panel.activeProfile(), 2);
    panel.pickProfile(1, "blade");
    EXPECT_EQ(guideOf(*doc, ids[0]).tube.midShape->name(), "blade");
    panel.setHold(2, 30.0);
    EXPECT_NEAR(guideOf(*doc, ids[1]).tube.tipHold, 0.3f, 1e-5f);
    panel.refresh(true);
    EXPECT_NEAR(panel.holdSlider(2)->value(), 30.0, 1e-3);
    // The mid's Apply: its shape and Length.
    panel.holdSlider(1)->setValue(10.0);
    panel.applyProfile(1);
    EXPECT_NEAR(guideOf(*doc, ids[0]).tube.midHold, 0.1f, 1e-5f);
    // One guide's tip changed: Mixed while both are targets.
    ASSERT_TRUE(doc->editTubes({ids[1]}, json{{"tipShape", "teardrop"}}).empty());
    panel.refresh(true);
    EXPECT_EQ(panel.profileBox(2)->currentData().toString(), QStringLiteral("*")) << "Mixed";
    // Unset (As root): the editor shows the root's, read-only.
    panel.pickProfile(2, "");
    EXPECT_FALSE(guideOf(*doc, ids[0]).tube.tipShape.has_value());
    EXPECT_FALSE(panel.editor()->editable());
    // A library shape on the mid, renamed: the mid keeps it.
    panel.setActiveProfile(1);
    panel.duplicateShape();  // (a built-in: Edit as Custom, the copy given to the mid)
    const std::string copy = panel.midChoice();
    ASSERT_TRUE(panel.libraryShape(copy));
    EXPECT_EQ(guideOf(*doc, ids[0]).tube.midShape->name(), copy);
    EXPECT_EQ(guideOf(*doc, ids[0]).tube.shapeName(), panel.choice()) << "the root's left alone";
    panel.startRename();
    panel.renameField()->setText(QStringLiteral("leaf"));
    panel.finishRename();
    EXPECT_EQ(panel.midChoice(), "leaf");
    EXPECT_EQ(guideOf(*doc, ids[0]).tube.midShape->name(), "leaf");
    // The brush's tubes: Wireframe on, Shaded off to start with; toggling one says so.
    EXPECT_TRUE(panel.wireframe());
    EXPECT_FALSE(panel.shaded());
    int display = 0;
    QObject::connect(&panel, &TubePanel::displayChanged, [&] { ++display; });
    panel.shadedBox()->click();
    EXPECT_TRUE(panel.shaded());
    EXPECT_EQ(display, 1);
}

TEST(AppTubes, ShapeBrushCardPaintsAChannelAndHoldsTheProfile) {
    auto doc = GroomDocument::open(kSampleGroom);
    ASSERT_TRUE(doc);
    BrushSession session;
    session.setDocument(doc.get());
    GroomTools tools;
    tools.setSession(&session);
    tools.setGroomName(QStringLiteral("sample"));
    TubePanel* tubes = tools.tubePanel();
    ASSERT_NE(tubes, nullptr);
    session.setTool("shape");
    tools.setTool("shape");
    BrushPanel* card = tools.card();
    EXPECT_TRUE(card->isAncestorOf(tubes)) << "the tubes' blocks are the card's";
    EXPECT_FALSE(tubes->isHidden());
    EXPECT_EQ(tubes->mode(), TubePanel::Mode::Edit);
    // No job switch any more (Maya's): the levels' row, what the brush paints, the brush, then the
    // Profile block always and Selected tubes folded; the root block is the Roots brush's.
    EXPECT_EQ(card->findChild<QWidget*>(QStringLiteral("tubeJobs")), nullptr);
    CardBlock* profile = tubes->profileBlock();
    EXPECT_FALSE(profile->isHidden());
    EXPECT_FALSE(tubes->levelsBlock()->isHidden());
    EXPECT_TRUE(tubes->rootsBlock()->isHidden()) << "the Roots brush's";
    EXPECT_FALSE(tubes->selectedBlock()->isHidden());
    EXPECT_TRUE(tubes->selectedBlock()->folded()) << "Selected tubes: folded";
    // The Profile block: Root, Mid and Tip tiles (their outlines as icons), the editor (132 px)
    // beside the picked profile's picker, Apply and Hold; the library in a ⋯ menu.
    EXPECT_TRUE(profile->titleLabel()->isHidden()) << "untitled";
    for (int k = 0; k < 3; ++k) {
        QToolButton* tile = tubes->profileTile(k);
        ASSERT_NE(tile, nullptr);
        EXPECT_TRUE(profile->isAncestorOf(tile));
        EXPECT_FALSE(tile->icon().isNull()) << "its outline";
    }
    EXPECT_TRUE(tubes->profileTile(0)->isChecked());
    EXPECT_TRUE(profile->isAncestorOf(tubes->editor()));
    EXPECT_TRUE(profile->isAncestorOf(tubes->applyButton()));
    EXPECT_TRUE(profile->isAncestorOf(tubes->shapeBox()));
    EXPECT_EQ(tubes->shapeBox()->parentWidget(), tubes->applyButton()->parentWidget()) << "Apply under the picker";
    EXPECT_EQ(tubes->editor()->width(), 132);
    tubes->setActiveProfile(2);
    EXPECT_TRUE(tubes->profileBox(2)->isVisibleTo(profile)) << "the Tip page beside the editor";
    EXPECT_FALSE(tubes->shapeBox()->isVisibleTo(profile));
    tubes->setActiveProfile(0);
    for (QWidget* w : {static_cast<QWidget*>(tubes->newButton()), static_cast<QWidget*>(tubes->renameButton()),
                       static_cast<QWidget*>(tubes->duplicateButton()), static_cast<QWidget*>(tubes->deleteButton())}) {
        EXPECT_TRUE(profile->isAncestorOf(w));
        EXPECT_TRUE(w->isHidden()) << "the library's actions: its ⋯ menu";
    }
    {
        QMenu menu;
        tubes->fillLibraryMenu(&menu);
        QStringList texts;
        for (QAction* a : menu.actions()) {
            if (!a->isSeparator()) texts << a->text();
        }
        EXPECT_EQ(texts, (QStringList{QStringLiteral("Rename..."), QStringLiteral("New Shape"), QStringLiteral("Duplicate"),
                                      QStringLiteral("Delete Shape")}));
        EXPECT_TRUE(menu.actions().back()->property("destructive").toBool()) << "Delete Shape in red";
    }
    EXPECT_TRUE(tubes->selectedBlock()->isAncestorOf(tubes->widthSlider())) << "Selected tubes: Width, Flatness, Twist";
    EXPECT_TRUE(tubes->selectedBlock()->isAncestorOf(tubes->smoothButton()));
    EXPECT_TRUE(tubes->tubeBlock()->isHidden());
    // What the brush paints on the tubes (Paints, untitled).
    auto* box = card->findChild<QWidget*>(QStringLiteral("tubeChannelBox"));
    ASSERT_NE(box, nullptr);
    EXPECT_FALSE(box->isHidden());
    std::vector<QString> labels;
    for (const char* name : {"tubeChannel_width", "tubeChannel_flatness", "tubeChannel_twist"}) {
        auto* chip = card->findChild<QToolButton*>(QLatin1String(name));
        ASSERT_NE(chip, nullptr) << name;
        labels.push_back(chip->text());
    }
    EXPECT_EQ(labels, (std::vector<QString>{QStringLiteral("Width"), QStringLiteral("Flatness"), QStringLiteral("Twist")}));
    EXPECT_TRUE(card->findChild<QToolButton*>(QStringLiteral("tubeChannel_width"))->isChecked());
    card->findChild<QToolButton*>(QStringLiteral("tubeChannel_twist"))->click();
    EXPECT_EQ(session.settings().brush.tubeChannel, TubeChannel::Twist);
    EXPECT_TRUE(card->findChild<QToolButton*>(QStringLiteral("tubeChannel_twist"))->isChecked());
    EXPECT_FALSE(card->findChild<QToolButton*>(QStringLiteral("tubeChannel_width"))->isChecked()) << "one at a time";
    // Another tool hides the chips and the tubes; Place shows the Tube block: the new guides'.
    tools.setTool("comb");
    EXPECT_TRUE(box->isHidden());
    EXPECT_TRUE(tubes->isHidden()) << "the tubes only with Place, Draw and Tube";
    tools.setTool("place");
    EXPECT_FALSE(tubes->isHidden());
    EXPECT_EQ(tubes->mode(), TubePanel::Mode::New);
    EXPECT_FALSE(tubes->tubeBlock()->isHidden());
    EXPECT_TRUE(tubes->profileBlock()->isHidden());
    EXPECT_TRUE(tubes->tubeBlock()->isAncestorOf(tubes->shapeBox())) << "the picker moves into the Tube block";
    EXPECT_TRUE(tubes->tubeBlock()->isAncestorOf(tubes->widthSlider()));
    EXPECT_TRUE(tubes->tubeBlock()->isAncestorOf(tubes->preview()));
    EXPECT_FALSE(tubes->preview()->editable()) << "a small read-only preview";
    tools.setTool("select");
    EXPECT_TRUE(tubes->isHidden()) << "Select's card is the selection's: the tubes are the Tube brush's";
    // The Roots brush: the levels' row and the root block, no brush, no Profile.
    session.setTool("roots");
    tools.setTool("roots");
    EXPECT_FALSE(tubes->isHidden());
    EXPECT_EQ(tubes->mode(), TubePanel::Mode::Roots);
    EXPECT_FALSE(tubes->rootsBlock()->isHidden());
    EXPECT_FALSE(tubes->levelsBlock()->isHidden());
    EXPECT_TRUE(tubes->profileBlock()->isHidden());
    EXPECT_TRUE(tubes->selectedBlock()->isHidden());
    EXPECT_TRUE(card->findChild<CardBlock*>(QStringLiteral("brushBlock"))->isHidden());
    EXPECT_TRUE(tubes->drawRootButton()->isChecked()) << "the Roots brush picked: its next click draws a root";
}

TEST(AppGroomTools, PickingAToolKeepsThePanelsScroll) {
    // Issue 114: a tile clicked leaves the panel where it is scrolled; only a card too short to
    // reach there scrolls up to its end.
    auto doc = GroomDocument::open(kSampleGroom);
    ASSERT_TRUE(doc);
    BrushSession session;
    session.setDocument(doc.get());
    GroomTools tools;
    tools.setSession(&session);
    tools.setGroomName(QStringLiteral("sample"));
    tools.resize(300, 360);
    tools.show();
    auto settle = [] {
        for (int i = 0; i < 5; ++i) QCoreApplication::processEvents();
    };
    QScrollBar* bar = tools.scrollArea()->verticalScrollBar();
    auto pick = [&](const char* tool) {
        session.setTool(tool);
        tools.setTool(tool);
        settle();
    };
    auto userScroll = [&](int value) {  // as a drag or the wheel does: an action of the bar's
        bar->setSliderPosition(value);
        bar->triggerAction(QAbstractSlider::SliderMove);
        EXPECT_EQ(bar->value(), value);
    };
    auto waitMs = [](int ms) {  // (the hold over: its timer run)
        QElapsedTimer clock;
        clock.start();
        while (clock.elapsed() < ms) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    };
    pick("comb");
    const int combMax = bar->maximum();
    pick("shape");
    const int tall = bar->maximum();
    ASSERT_GT(tall, combMax) << "the Tube tool's card is the longer";
    const int at = combMax / 2;
    ASSERT_GT(at, 0) << "Comb's card scrolls too";
    userScroll(at);
    for (const char* tool : {"comb", "shape", "comb", "shape"}) {  // a tile clicked: the panel stays
        pick(tool);
        EXPECT_EQ(bar->value(), at) << tool;
    }
    waitMs(1600);  // (after the card's layouts settle: still there)
    EXPECT_EQ(bar->value(), at);
    // Moved by something else while the card lays out (the focus passed on down the panel): back.
    pick("comb");
    bar->setValue(0);
    EXPECT_EQ(bar->value(), at);
    // Below where Comb's card reaches: Comb at its end; the Tube tool picked straight back (Comb
    // still holding), where it was.
    waitMs(1600);
    pick("shape");
    userScroll(tall - 20);
    pick("comb");
    EXPECT_EQ(bar->value(), bar->maximum());
    EXPECT_LT(bar->value(), tall - 20);
    pick("shape");
    EXPECT_EQ(bar->value(), tall - 20);
    // The user's own scrolling while it holds: theirs.
    pick("comb");
    userScroll(0);
    settle();
    EXPECT_EQ(bar->value(), 0);
}

TEST(AppGroomTools, PillsWrapLeftToRightAtTheirOwnWidths) {
    // A pill row (the tool card's toggles, the guides' display popup): each pill its text's width,
    // 6 px apart, a new row when the next would run past the edge; a pill a row's height less 2,
    // fully round, the theme's sheet giving its off and on looks.
    QWidget host;
    host.setStyleSheet(theme::styleSheet());
    FlowLayout* flow = nullptr;
    QWidget* row = pillRow(&host, &flow);
    std::vector<QToolButton*> pills;
    for (const char* text : {"Mirror", "Pressure", "Keep off scalp", "Stretch"}) {
        pills.push_back(makePill(QString::fromLatin1(text), {}, row));
        flow->addWidget(pills.back());
    }
    pills[1]->setChecked(true);
    for (QToolButton* p : pills) p->ensurePolished();
    const int height = theme::rowHeight() - 2;
    EXPECT_EQ(pills[0]->maximumHeight(), height) << "a row's height less 2";
    EXPECT_LT(pills[0]->sizeHint().width(), pills[2]->sizeHint().width()) << "each its text's width";
    const QString sheet = theme::styleSheet();
    EXPECT_TRUE(sheet.contains(QStringLiteral("border-radius: %1px").arg((theme::rowHeight() - 2) / 2)));
    EXPECT_TRUE(sheet.contains(theme::uiColor("selection").name())) << "on: the selection fill";
    // Wide: one row, left to right, 6 px apart.
    int wide = 0;
    for (QToolButton* p : pills) wide += p->sizeHint().width() + 6;
    flow->setGeometry(QRect(0, 0, wide, flow->heightForWidth(wide)));
    for (std::size_t i = 0; i < pills.size(); ++i) {
        EXPECT_EQ(pills[i]->width(), pills[i]->sizeHint().width());
        EXPECT_EQ(pills[i]->height(), height);
        EXPECT_EQ(pills[i]->y(), 0);
        if (i > 0) EXPECT_EQ(pills[i]->x(), pills[i - 1]->geometry().right() + 1 + 6);
    }
    EXPECT_EQ(flow->heightForWidth(wide), height);
    // Narrow: the pill that would run past the edge starts the next row at the left.
    const int narrow = pills[0]->sizeHint().width() + 6 + pills[1]->sizeHint().width() + 4;
    flow->setGeometry(QRect(0, 0, narrow, flow->heightForWidth(narrow)));
    EXPECT_EQ(pills[1]->y(), 0);
    EXPECT_EQ(pills[2]->x(), 0);
    EXPECT_EQ(pills[2]->y(), height + 6);
    EXPECT_GT(flow->heightForWidth(narrow), flow->heightForWidth(wide));
    // In a popup (the guides' display): as tall as its pills wrapped at the popup's own width.
    QWidget anchor;
    anchor.resize(20, 20);
    anchor.show();
    PopupPanel popup(nullptr, narrow + 16);
    popup.setStyleSheet(theme::styleSheet());
    FlowLayout* popupFlow = nullptr;
    QWidget* popupRow = pillRow(&popup, &popupFlow);
    for (const char* text : {"Mirror", "Pressure", "Keep off scalp", "Stretch"}) popupFlow->addWidget(makePill(QString::fromLatin1(text), {}, popupRow));
    popup.add(popupRow);
    popup.showUnder(&anchor);
    EXPECT_GE(popup.height(), popupFlow->heightForWidth(narrow) + 16) << "the wrapped rows fit";
    popup.hide();
}

TEST(AppGroomTools, TilesFillTheRowsAndTheColumnsFollowTheWidth) {
    // The grid: every tile one height and minimum width (labeled 50 x 56, icons alone 44 x 44; 28 px
    // two-tone icons in their category's color); as many to a row as (width + spacing) / (tile +
    // spacing), at most five, the row's width split evenly between them.
    GroomTools tools;
    tools.setGroomName(QStringLiteral("sample"));
    EXPECT_FALSE(tools.scrollArea()->isAncestorOf(tools.tabBar())) << "the pages' tabs pinned under the header";
    EXPECT_TRUE(tools.topPart()->isAncestorOf(tools.tile("comb")));
    EXPECT_TRUE(tools.scrollArea()->isAncestorOf(tools.topPart())) << "the panel scrolls: the grid too";
    // The header pinned over the scroll area (issue 73): the eyes, the Graph Editor and More stay in view.
    for (QWidget* w : {static_cast<QWidget*>(tools.eyeButton()), static_cast<QWidget*>(tools.guidesEyeButton()),
                       static_cast<QWidget*>(tools.graphButton())}) {
        EXPECT_TRUE(tools.header()->isAncestorOf(w));
        EXPECT_FALSE(tools.scrollArea()->isAncestorOf(w)) << "the header does not scroll";
    }
    EXPECT_TRUE(tools.scrollArea()->isAncestorOf(tools.card()));
    auto* grid = qobject_cast<ToolGrid*>(tools.tile("comb")->parentWidget());
    ASSERT_NE(grid, nullptr);
    for (const bool labels : {true, false}) {
        tools.setTileLabels(labels);
        const QSize tile = labels ? QSize(50, 56) : QSize(44, 44);
        EXPECT_EQ(grid->tile(), tile) << "labels " << labels;
        for (const int width : {120, 200, 252, 320, 480}) {
            const int columns = grid->columnsFor(width);
            EXPECT_EQ(columns, std::min(5, (width + grid->spacing()) / (tile.width() + grid->spacing()))) << width << ": as many as fit, at most five";
            grid->resize(width, grid->heightForWidth(width));
            QResizeEvent resized(grid->size(), QSize());  // a hidden widget gets its resize event on show
            QCoreApplication::sendEvent(grid, &resized);
            const int even = (width - (columns - 1) * grid->spacing()) / columns;
            int lefts = 0, rights = 0;
            for (QAbstractButton* t : grid->findChildren<QAbstractButton*>()) {
                EXPECT_EQ(t->height(), tile.height());
                EXPECT_GE(t->width(), tile.width());
                EXPECT_LE(std::abs(t->width() - even), 1) << "the row split evenly at " << width;
                EXPECT_LE(t->geometry().right(), width - 1);
                if (t->x() == 0) ++lefts;
                if (t->geometry().right() == width - 1) ++rights;
            }
            EXPECT_GT(lefts, 0);
            EXPECT_GT(rights, 0) << "a full row reaches the grid's right edge at " << width;
        }
        EXPECT_GT(grid->heightForWidth(120), grid->heightForWidth(480)) << "narrower: more rows";
    }
    QAbstractButton* comb = tools.tile("comb");
    EXPECT_EQ(qobject_cast<QToolButton*>(comb)->iconSize(), QSize(28, 28));
    // Two-tone artwork in the tool's category color (the theme's icons.shape for Comb), greyed when
    // the tile is disabled (a tool that can't edit the picked corrective).
    auto hasColor = [](const QImage& image, const QColor& color) {
        for (int y = 0; y < image.height(); ++y) {
            for (int x = 0; x < image.width(); ++x) {
                const QColor c = image.pixelColor(x, y);
                if (c.alpha() > 240 && std::abs(c.red() - color.red()) + std::abs(c.green() - color.green()) + std::abs(c.blue() - color.blue()) < 24) return true;
            }
        }
        return false;
    };
    const QColor shape = theme::toolIconColor(groomlab::BrushCategory::Shape, "comb");
    const QIcon combIcon = comb->icon();
    EXPECT_TRUE(hasColor(combIcon.pixmap(QSize(24, 24), QIcon::Normal, QIcon::Off).toImage(), shape)) << "the category's color at rest";
    EXPECT_FALSE(hasColor(combIcon.pixmap(QSize(24, 24), QIcon::Disabled, QIcon::Off).toImage(), shape)) << "greyed when disabled";
    // The Paint tab is painting: no Paint tile shows (it is kept, hidden, not in a grid).
    auto* paint = qobject_cast<QToolButton*>(tools.tile("paint"));
    ASSERT_NE(paint, nullptr);
    EXPECT_FALSE(paint->isVisibleTo(&tools));
    EXPECT_EQ(qobject_cast<ToolGrid*>(paint->parentWidget()), nullptr);
    EXPECT_EQ(paint->toolButtonStyle(), Qt::ToolButtonTextBesideIcon);
    EXPECT_EQ(paint->sizePolicy().horizontalPolicy(), QSizePolicy::Expanding);
    EXPECT_EQ(paint->maximumWidth(), QWIDGETSIZE_MAX);
}

TEST(AppGroomTools, TheCardsBlocksInOrderPerTool) {
    // Every card: the title (the ? holds the hint and the gestures, then the short line), Brush,
    // the tool's own block(s), Applies to; a block only with rows.
    auto doc = GroomDocument::open(kSampleGroom);
    ASSERT_TRUE(doc);
    BrushSession session;
    session.setDocument(doc.get());
    GroomTools tools;
    tools.setSession(&session);
    tools.setGroomName(QStringLiteral("sample"));
    BrushPanel* card = tools.card();
    using Titles = std::vector<std::string>;
    const std::vector<std::pair<std::string, Titles>> cases = {
        // (Applies to and Mirror across: in More settings, folded; the new guides' Tube there too.)
        {"comb", {"Brush"}},  // Stretch: a toggles row chip
        {"smooth", {"Brush", "Evens out"}},
        {"flow", {"Brush", "Flow"}},  // Mirror (issue 105)
        {"place", {"New guides"}},
        {"draw", {"New guides"}},
        {"shape", {"Tube hierarchy", "Paints", "Brush", "Profile", "Selected tubes"}},  // the levels' row first
        {"roots", {"Tube hierarchy", "Tube roots"}},
        {"select", {}},
        {"erase", {"Brush", "Erases"}},
        {"lengths", {"Keys"}},
        {"part", {"Parts"}},
        {"freeze", {"Brush"}},
    };
    for (const auto& [tool, want] : cases) {
        tools.setTool(tool);
        EXPECT_EQ(card->blockTitles(), want) << tool;
        EXPECT_FALSE(card->isHidden()) << tool;
        const groomlab::BrushEntry* e = brushEntry(tool);
        // Over the card: what the tool does (the catalog's hint, its first sentence without its
        // asides in parentheses); the whole hint in its tooltip when that cut it.
        const QString hint = QString::fromStdString(e->hint);
        const QString plain = QString(hint).remove(QRegularExpression(QStringLiteral(R"(\s*\([^()]*\))")));
        EXPECT_TRUE(tools.noToolLabel()->text().startsWith(plain.left(16))) << tool;
        EXPECT_FALSE(tools.noToolLabel()->text().contains(QLatin1Char('('))) << tool;
        if (tools.noToolLabel()->text().size() < hint.size()) EXPECT_EQ(tools.noToolLabel()->toolTip(), hint) << tool;
        EXPECT_TRUE(tools.tile(tool)->toolTip().contains(QString::fromStdString(e->hint).left(20).toHtmlEscaped())) << tool << ": the tile has the hint";
    }
    // The card's header: the tool's name and what it does (its first sentence); the gestures are a brush tile's tip.
    tools.setTool("comb");
    ASSERT_NE(card->findChild<QLabel*>(QStringLiteral("toolCardTitle")), nullptr);
    EXPECT_EQ(card->findChild<QLabel*>(QStringLiteral("toolCardTitle"))->text(), QStringLiteral("Comb"));
    EXPECT_TRUE(card->findChild<QLabel*>(QStringLiteral("toolCardHint"))->isHidden()) << "one header line: the hint is the title's tip";
    EXPECT_FALSE(card->findChild<QLabel*>(QStringLiteral("toolCardTitle"))->toolTip().isEmpty());
    EXPECT_TRUE(card->editing().contains(QStringLiteral(" on Base groom"))) << card->editing().toStdString();
    EXPECT_EQ(card->findChild<QLabel*>(QStringLiteral("toolCardShort")), nullptr);
    EXPECT_TRUE(tools.tile("comb")->toolTip().contains(QStringLiteral("Page Up / Down")));
    EXPECT_FALSE(tools.tile("part")->toolTip().contains(QStringLiteral("Page Up / Down"))) << "not a brush";
    EXPECT_EQ(card->findChild<QLabel*>(QStringLiteral("gestures")), nullptr);
    // Mirror: the toggles row's first chip; across what in More settings.
    auto* toggles = card->findChild<QWidget*>(QStringLiteral("brushToggles"));
    auto* more = card->findChild<QWidget*>(QStringLiteral("moreSettings"));
    ASSERT_TRUE(toggles && more);
    EXPECT_TRUE(toggles->isAncestorOf(tools.symmetryBox()));
    EXPECT_TRUE(more->isAncestorOf(tools.symmetryMode()));
    // The toggles are pills (the Simple layout's Chip), each its text's width.
    for (const char* name : {"symmetryOn", "pressure", "collide", "stretch", "straighten", "chip_paintWholeFaces"}) {
        auto* pill = toggles->findChild<QToolButton*>(QLatin1String(name));
        ASSERT_NE(pill, nullptr) << name;
        EXPECT_EQ(pill->property("role").toString(), QStringLiteral("pill")) << name;
        EXPECT_EQ(pill->sizePolicy().horizontalPolicy(), QSizePolicy::Fixed) << name;
    }
    // No tool: one muted line, no card.
    tools.setTool({});
    EXPECT_TRUE(card->isHidden());
    EXPECT_FALSE(tools.noToolLabel()->isHidden());
    EXPECT_EQ(tools.findChild<QLabel*>(QStringLiteral("toolHeading")), nullptr) << "no TOOL heading";
}

TEST(AppTubes, TubeRootsAndTheHierarchyFromTheCard) {
    // The Roots card's root block (the core's root tool through the brush session) and the levels'
    // row, as Maya's root_tube_card.py: a mode's button starts it and again goes back to Draw root;
    // Finish edit while editing; Add splits a level deeper (shown, picked), Remove takes it back.
    auto doc = GroomDocument::open(kSampleGroom);
    ASSERT_TRUE(doc);
    BrushSession session;
    session.setDocument(doc.get());
    OrbitCamera camera;
    camera.frame(doc->sceneBounds());
    session.setView(camera, 800, 600);
    TubePanel panel;
    panel.setSession(&session);
    panel.setMode(TubePanel::Mode::Roots);
    EXPECT_FALSE(panel.rootsBlock()->isHidden());
    EXPECT_FALSE(panel.levelsBlock()->isHidden());
    EXPECT_TRUE(panel.colors()) << "Colors on, as Maya's";
    // The tubes' display (the guides display's Tubes block): the look alone; whether they show with
    // every tool is the popup's Tubes pill (no Always visible, no Show tubes, no Level here).
    EXPECT_EQ(panel.displayBlock()->findChild<QCheckBox*>(QStringLiteral("tubesAlwaysVisible")), nullptr);
    EXPECT_EQ(panel.displayBlock()->findChild<QCheckBox*>(QStringLiteral("displayTubes")), nullptr);
    EXPECT_EQ(panel.displayBlock()->findChild<QComboBox*>(QStringLiteral("tubeViewLevel")), nullptr);
    for (const char* look : {"tubeShadedPill", "tubeWireframePill", "tubeColorsPill", "tubeLevelColorsPill"}) {
        EXPECT_TRUE(panel.displayBlock()->findChild<QToolButton*>(QLatin1String(look))) << look;
    }
    int changes = 0;
    QObject::connect(&panel, &TubePanel::rootModeChanged, [&changes] { ++changes; });
    // Draw root: the root mode, placing; the card's id the Roots brush's; again: Draw root again
    // (the outline being drawn dropped).
    panel.drawRootButton()->click();
    EXPECT_TRUE(session.rootMode());
    EXPECT_EQ(session.roots().mode(), RootTubeTool::Mode::Place);
    EXPECT_EQ(session.toolId(), "roots");
    EXPECT_TRUE(panel.drawRootButton()->isChecked());
    EXPECT_GT(changes, 0);
    panel.drawRootButton()->click();
    EXPECT_TRUE(session.rootMode());
    EXPECT_EQ(session.roots().mode(), RootTubeTool::Mode::Place);
    EXPECT_TRUE(panel.drawRootButton()->isChecked());
    // Edit roots on a groom with no root tubes: drawing one instead, as Maya's tool says.
    panel.editRootsButton()->click();
    EXPECT_TRUE(session.rootMode());
    EXPECT_EQ(session.roots().mode(), RootTubeTool::Mode::Place);
    EXPECT_TRUE(panel.drawRootButton()->isChecked());
    EXPECT_EQ(panel.editRootsButton()->text(), QStringLiteral("Edit roots"));
    // Select root: Delete and Duplicate wait for a root picked; again: back to Draw root.
    panel.selectRootButton()->click();
    EXPECT_EQ(session.roots().mode(), RootTubeTool::Mode::Select);
    EXPECT_FALSE(panel.deleteRootsButton()->isEnabled());
    EXPECT_FALSE(panel.duplicateRootsButton()->isEnabled());
    panel.selectRootButton()->click();
    EXPECT_EQ(session.roots().mode(), RootTubeTool::Mode::Place);
    EXPECT_FALSE(panel.selectRootButton()->isChecked());
    panel.selectRootButton()->click();
    EXPECT_EQ(session.roots().mode(), RootTubeTool::Mode::Select);
    // The levels' ⋯: Lock view, Mixed view, Colors per level (checked as they stand).
    {
        QMenu menu;
        panel.fillLevelMenu(&menu);
        ASSERT_EQ(menu.actions().size(), 3);
        EXPECT_EQ(menu.actions()[0]->text(), QStringLiteral("Lock view"));
        EXPECT_TRUE(menu.actions()[1]->isChecked()) << "Mixed view on";
        EXPECT_FALSE(panel.levelColors());
        menu.actions()[2]->trigger();
        EXPECT_TRUE(panel.levelColors());
        menu.actions()[2]->trigger();
    }
    session.setTool("comb");  // another tool: the root mode put away
    EXPECT_FALSE(session.rootMode());
    EXPECT_EQ(session.toolId(), "comb");

    // The hierarchy: one level; Add splits the base group's tubes (one undo step), level 2 shown
    // and picked; level 1 again; Remove: one level, the guides as they were.
    panel.refreshRoots();
    ASSERT_FALSE(panel.levelBase().empty());
    EXPECT_EQ(panel.levels().size(), 1u);
    const std::size_t guides = doc->session().authoredHierarchy()->guides().size();
    panel.addLevel();
    EXPECT_EQ(panel.levels().size(), 2u);
    EXPECT_EQ(panel.shownLevel(), 2);
    EXPECT_EQ(session.settings().brush.group, panel.levels()[1]);
    EXPECT_GT(doc->session().authoredHierarchy()->guides().size(), guides);
    // Its guides alone through the level view (mixedView), the groups' eyes left alone.
    EXPECT_EQ(doc->mixedView(), panel.levelBase() + ":2");
    EXPECT_TRUE(doc->hiddenGroups().empty()) << "no eye flipped";
    panel.showLevel(1);
    EXPECT_EQ(panel.shownLevel(), 1);
    EXPECT_EQ(doc->mixedView(), panel.levelBase() + ":1");
    // Mixed view off: the level alone, no tubes of the levels above (":solo"); on again.
    QCheckBox* mixed = panel.findChild<QCheckBox*>(QStringLiteral("tubeMixedView"));
    ASSERT_TRUE(mixed);
    mixed->setChecked(false);
    EXPECT_EQ(doc->mixedView(), panel.levelBase() + ":1:solo");
    mixed->setChecked(true);
    EXPECT_EQ(doc->mixedView(), panel.levelBase() + ":1");
    panel.removeLevel();
    EXPECT_EQ(panel.levels().size(), 1u);
    EXPECT_EQ(doc->session().authoredHierarchy()->guides().size(), guides);
}

TEST(AppGroomTools, NoSelectedOnlyButFrontFacingOnlyInThePanel) {
    // Selected only keeps its default (off): nothing in the panel sets it. Front facing only (on)
    // is a pill on every brush that uses it and on Select (issue 169).
    auto doc = GroomDocument::open(kSampleGroom);
    ASSERT_TRUE(doc);
    BrushSession session;
    session.setDocument(doc.get());
    GroomTools tools;
    tools.setSession(&session);
    tools.setGroomName(QStringLiteral("sample"));
    for (const char* tool : {"comb", "smooth", "shape", "paint", "freeze", "flow", "erase", "cut"}) {
        tools.setTool(tool);
        for (QAbstractButton* b : tools.findChildren<QAbstractButton*>()) {
            const QString text = b->text();
            EXPECT_FALSE(text.contains(QStringLiteral("Selected only"), Qt::CaseInsensitive)) << tool;
        }
        EXPECT_EQ(tools.findChild<QWidget*>(QStringLiteral("selectedOnly")), nullptr);
    }
    for (const char* tool : {"comb", "select"}) {
        tools.setTool(tool);
        auto* front = tools.findChild<QAbstractButton*>(QStringLiteral("frontFacingOnly"));
        ASSERT_NE(front, nullptr) << tool;
        EXPECT_FALSE(front->isHidden()) << tool;
        EXPECT_TRUE(front->isChecked()) << tool;
    }
    tools.setTool("place");
    EXPECT_TRUE(tools.findChild<QAbstractButton*>(QStringLiteral("frontFacingOnly"))->isHidden());
    EXPECT_FALSE(session.settings().selectedOnly);
    EXPECT_TRUE(session.settings().maskByScalp);
    // Gone from the top too: the group combo, Isolate's check box, the Symmetry row.
    EXPECT_EQ(tools.findChild<QWidget*>(QStringLiteral("targetRow")), nullptr);
    EXPECT_EQ(tools.findChild<QComboBox*>(QStringLiteral("brushGroup")), nullptr);
    EXPECT_EQ(tools.findChild<QWidget*>(QStringLiteral("section_tubes")), nullptr);
    EXPECT_EQ(tools.findChild<QWidget*>(QStringLiteral("section_sculptDisplay")), nullptr);
}

TEST(AppGroomTools, PaintsValueAndFillAreInThePaintCard) {
    auto doc = GroomDocument::open(kSampleGroom);
    ASSERT_TRUE(doc);
    BrushSession session;
    session.setDocument(doc.get());
    GroomTools tools;
    tools.setSession(&session);
    tools.setGroomName(QStringLiteral("sample"));
    MapsPanel maps;
    maps.setSession(&session);
    maps.setDocument(doc.get());
    maps.setActions({{"map.new", {[](const ui::json&, bool) {}}}, {"map.import", {[](const ui::json&, bool) {}}},
                     {"map.rename", {[](const ui::json&, bool) {}}}},
                    {});
    tools.setPaintContent(&maps);
    ASSERT_TRUE(tools.showTab(QStringLiteral("paint")));
    BrushPanel* card = tools.card();
    EXPECT_EQ(card->tool(), "paint") << "the Paint tab's card is Paint's";
    EXPECT_FALSE(card->isHidden());
    // What a stroke paints first (untitled under the header), then the brush's numbers; the stamp in More.
    EXPECT_EQ(card->blockTitles(), (std::vector<std::string>{"Paint", "Brush"}));
    EXPECT_TRUE(card->editing().startsWith(QStringLiteral("no map yet")) || card->editing().startsWith(QStringLiteral("on "))) << card->editing().toStdString();
    auto* block = card->findChild<CardBlock*>(QStringLiteral("paintBlock"));
    ASSERT_NE(block, nullptr);
    auto* brushBlock = card->findChild<CardBlock*>(QStringLiteral("brushBlock"));
    ASSERT_NE(brushBlock, nullptr);
    EXPECT_TRUE(block->titleLabel()->isHidden());
    EXPECT_TRUE(brushBlock->titleLabel()->isHidden()) << "the card's header names the tool";
    EXPECT_TRUE(card->findChild<QWidget*>(QStringLiteral("moreSettings"))->isAncestorOf(card->findChild<QWidget*>(QStringLiteral("alphaBox"))));
    EXPECT_TRUE(block->isAncestorOf(maps.paintControls())) << "Mode, Value + Fill, the color: the card's";
    EXPECT_FALSE(maps.isAncestorOf(maps.paintControls()));
    auto* fill = card->findChild<QPushButton*>(QStringLiteral("paintFill"));
    ASSERT_NE(fill, nullptr);
    EXPECT_TRUE(block->isAncestorOf(fill));
    bool value = false;
    for (ValueSlider* s : block->findChildren<ValueSlider*>()) value = value || s->caption() == QStringLiteral("Value");
    EXPECT_TRUE(value);
    // Whole Faces: the brush fills the faces under it (BrushToolSettings::paintWholeFaces).
    auto* wholeFaces = card->findChild<QCheckBox*>(QStringLiteral("paintWholeFaces"));
    ASSERT_NE(wholeFaces, nullptr);
    EXPECT_TRUE(block->isAncestorOf(wholeFaces));
    EXPECT_FALSE(session.settings().paintWholeFaces);
    wholeFaces->setChecked(true);
    EXPECT_TRUE(session.settings().paintWholeFaces);
    auto* wholeChip = card->findChild<QAbstractButton*>(QStringLiteral("chip_paintWholeFaces"));
    ASSERT_TRUE(wholeChip) << "Whole faces: the toggles row's chip";
    EXPECT_TRUE(wholeChip->isChecked());
    wholeFaces->setChecked(false);
    EXPECT_FALSE(session.settings().paintWholeFaces);
    // On a guide map the same setting reads Whole Guides: each guide the brush reaches filled root to
    // tip (issue 157); on a scalp map Whole Faces again.
    ASSERT_EQ(doc->createMap("wholeLayer", "guides", false, 0.5f), "");
    ASSERT_EQ(doc->createMap("wholeMask", "vertices", false, 0.5f), "");
    maps.refresh();
    maps.selectMap("wholeLayer");
    EXPECT_TRUE(maps.wholeGuides());
    EXPECT_EQ(wholeChip->text(), QStringLiteral("Whole guides"));
    EXPECT_TRUE(wholeChip->toolTip().contains(QStringLiteral("root to tip"))) << wholeChip->toolTip().toStdString();
    maps.selectMap("wholeMask");
    EXPECT_FALSE(maps.wholeGuides());
    EXPECT_EQ(wholeChip->text(), QStringLiteral("Whole faces"));
    // The tool's card right under the grid, the tab's list under it; on Paint the Maps list first
    // (what is painted, then how): the header's + New Map and Import glyphs, the picked map's box.
    EXPECT_EQ(maps.bar()->ids(), (std::vector<std::string>{"map.new", "map.import"}));
    QLayout* work = tools.card()->parentWidget()->layout();
    ASSERT_NE(work, nullptr);
    EXPECT_GT(work->indexOf(tools.findChild<QWidget*>(QStringLiteral("list_paint"))), work->indexOf(tools.card())) << "Paint: the card over the maps";
    ASSERT_TRUE(tools.showTab(QStringLiteral("tools")));
    EXPECT_GT(work->indexOf(tools.findChild<QWidget*>(QStringLiteral("list_tools"))), work->indexOf(tools.card())) << "Tools: the card first";
    // Photos: no card.
    ASSERT_TRUE(tools.showTab(QStringLiteral("photos")));
    EXPECT_TRUE(card->isHidden());
    EXPECT_TRUE(tools.noToolLabel()->isHidden());
}

TEST(AppGroomTools, GuideGroupsAlwaysOpenAndAPickedRowSetsTheGroup) {
    auto doc = GroomDocument::open(kSampleGroom);
    ASSERT_TRUE(doc);
    BrushSession session;
    session.setDocument(doc.get());
    GroomTools tools;
    tools.setSession(&session);
    tools.setGroomName(QStringLiteral("sample"));
    GuidesPanel guides;
    guides.setDocument(doc.get());
    tools.setGroupsContent(&guides);
    tools.resize(300, 900);
    tools.show();
    QCoreApplication::processEvents();
    guides.refresh();
    // Always open: no folding header; Isolate's eye and + New Group in its header.
    EXPECT_TRUE(guides.findChildren<Section*>().empty());
    EXPECT_TRUE(guides.header()->isAncestorOf(tools.isolateButton()));
    EXPECT_TRUE(guides.isVisible());
    QTreeWidget* tree = guides.tree();
    ASSERT_GT(tree->topLevelItemCount(), 0);
    EXPECT_TRUE(tree->isHeaderHidden()) << "plain rows";
    EXPECT_EQ(tree->columnCount(), 3) << "the dot and name, the count, the eye";
    EXPECT_EQ(guides.header()->countLabel()->text(), QString::number(doc->session().authoredHierarchy()->groups().size()));
    EXPECT_TRUE(tree->isVisible());
    EXPECT_FALSE(guides.groupBox()->isVisible()) << "a row's segments: a popup under its icon";
    // A click on a row: the brushes' group (and level).
    QTreeWidgetItem* row = tree->topLevelItem(tree->topLevelItemCount() - 1);
    const std::string name = row->data(0, Qt::UserRole).toString().toStdString();
    session.settings().brush.group.clear();
    session.settings().brush.level = -1;
    int changed = 0;
    QObject::connect(&tools, &GroomTools::settingsChanged, [&] { ++changed; });
    emit tree->itemClicked(row, 0);
    EXPECT_EQ(session.settings().brush.group, name);
    EXPECT_EQ(session.settings().brush.level, 0);
    EXPECT_EQ(changed, 1);
    EXPECT_EQ(tools.currentGroup(), name);
    // Isolate: the eye; the picked group then.
    EXPECT_EQ(tools.isolatedGroup(), "");
    tools.isolateButton()->setChecked(true);
    EXPECT_EQ(tools.isolatedGroup(), name);
    // The eye column hides a group (not a pick).
    session.settings().brush.group = "elsewhere";
    emit tree->itemClicked(row, 2);
    EXPECT_EQ(session.settings().brush.group, "elsewhere");
    EXPECT_EQ(doc->hiddenGroups().count(name), 1u);
}

TEST(AppGroomTools, TheFlowCardCountsTheArrows) {
    auto doc = GroomDocument::open(kSampleGroom);
    ASSERT_TRUE(doc);
    BrushSession session;
    session.setDocument(doc.get());
    GroomTools tools;
    tools.setSession(&session);
    tools.setGroomName(QStringLiteral("sample"));
    session.setTool("flow");
    tools.setTool("flow");
    BrushPanel* card = tools.card();
    auto* count = card->findChild<QLabel*>(QStringLiteral("flowCount"));
    auto* clear = card->findChild<QPushButton*>(QStringLiteral("clearFlow"));
    ASSERT_TRUE(count && clear);
    tools.setFlowCount(34, 2);
    EXPECT_EQ(count->text(), QStringLiteral("34 arrows \u00b7 2 sinks"));
    EXPECT_TRUE(clear->isEnabled());
    EXPECT_EQ(BrushPanel::flowCountText(1, 1), QStringLiteral("1 arrow \u00b7 1 sink"));
    tools.setFlowCount(0, 0);
    EXPECT_EQ(count->text(), QStringLiteral("No flow arrows yet"));
    EXPECT_FALSE(clear->isEnabled());
    EXPECT_NE(clear->toolTip().indexOf(QStringLiteral("one undo step")), -1) << "the tip of GroomLab > Utilities > Delete All Flow Arrows";
}

TEST(AppTubes, WidthFollowsTheLengthUnit) {
    // Edit > Units' lengths (as Maya's View > Units): "Width (mm)", the slider in mm; the tube Place
    // and Draw give new guides stays in scene units.
    const std::string before = unitChoice("length");
    setUnitChoice("length", "scene");
    TubePanel panel;
    EXPECT_EQ(panel.widthCaption(), QStringLiteral("Width (units)"));
    EXPECT_DOUBLE_EQ(panel.widthSlider()->value(), 0.1);
    setUnitChoice("length", "mm");
    panel.refreshUnits();
    EXPECT_EQ(panel.widthCaption(), QStringLiteral("Width (mm)"));
    EXPECT_NEAR(panel.widthSlider()->value(), 1.0, 1e-9) << "0.1 cm shown as 1 mm";
    EXPECT_NEAR(json::parse(panel.placement()).at("width").get<double>(), 0.1, 1e-9);
    setUnitChoice("length", "cm");
    panel.refreshUnits();
    EXPECT_EQ(panel.widthCaption(), QStringLiteral("Width (cm)"));
    EXPECT_NEAR(panel.widthSlider()->value(), 0.1, 1e-9);
    setUnitChoice("length", before);
}

}  // namespace groomlab::app
