// SPDX-License-Identifier: Apache-2.0
// GroomLab > Feather Designer... in the app (feather_designer_window.h, issue 178): a Feather
// Designs node's designs drawn on the canvas (a drag, its barbs following, one undo step on
// release), traced, cleared, mirrored, and the designs added, renamed, shared out and removed.

#include <cstdlib>
#include <filesystem>

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QKeyEvent>
#include <QListWidget>
#include <QMouseEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QToolButton>

#include <gtest/gtest.h>

#include "app_actions.h"
#include "card_parts.h"
#include "feather_designer_window.h"
#include "glass.h"
#include "groom_document.h"
#include "groomlab/feather_designs.h"
#include "main_window.h"
#include "param_editors.h"

namespace groomlab::app {
namespace {

namespace fs = std::filesystem;

std::string featherSample() {
    const fs::path dir = fs::temp_directory_path() / "groomlab_app_feather_designer";
    fs::remove_all(dir);
    fs::create_directories(dir);
    const fs::path copy = dir / "sample.groom";
    fs::copy_file(fs::u8path(std::string(GROOMLAB_TEST_DATA) + "/strokes/strokes.groom"), copy, fs::copy_options::overwrite_existing);
    return copy.u8string();
}

void mouse(QWidget* w, QEvent::Type type, const QPointF& at, Qt::MouseButton button = Qt::LeftButton) {
    const Qt::MouseButtons held = type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::MouseButtons(button);
    QMouseEvent e(type, at, w->mapToGlobal(at), button, held, Qt::NoModifier);
    QApplication::sendEvent(w, &e);
}

TEST(AppFeatherDesigner, DrawTraceAndEditTheDesigns) {
    MainWindow window;
    window.resize(1280, 800);
    ASSERT_TRUE(window.openGroom(QString::fromStdString(featherSample())));
    GroomDocument* doc = window.document();

    // No Grow Feathers node yet: nothing to draw.
    FeatherDesignerWindow* designer = window.openFeatherDesigner();
    ASSERT_TRUE(designer);
    EXPECT_TRUE(designer->designs().empty());
    // + with no feathers yet grows them (Add > Feathers with that design), one undo step.
    ASSERT_TRUE(designer->addDesign(QStringLiteral("contour"))) << designer->status().toStdString();
    ASSERT_EQ(doc->featherDesignsNodes().size(), 1u);
    EXPECT_EQ(designer->node().toStdString(), doc->featherDesignsNodes()[0]);
    ASSERT_EQ(designer->designs().size(), 1u);
    EXPECT_EQ(designer->designs()[0].name, "contour");
    EXPECT_EQ(doc->undo(), "");
    EXPECT_TRUE(doc->featherDesignsNodes().empty());

    // Add > Feathers makes one: the open window shows its designs.
    ASSERT_TRUE(window.addFeathers({QStringLiteral("contour"), QStringLiteral("down")}, false));
    const std::vector<std::string> nodes = doc->featherDesignsNodes();
    ASSERT_EQ(nodes.size(), 1u);
    EXPECT_EQ(designer->node().toStdString(), nodes[0]);
    ASSERT_EQ(designer->designs().size(), 2u);
    EXPECT_EQ(designer->designs()[0].name, "contour");
    EXPECT_EQ(designer->selectedDesign(), 0);
    FeatherCanvas* canvas = designer->canvas();
    EXPECT_FALSE(canvas->shape().empty()) << "the preset opens drawn (its outline, flow lines)";
    EXPECT_GT(canvas->preview().lines.size(), 10u);
    designer->resize(940, 680);
    designer->show();
    QCoreApplication::processEvents();

    // Trace: the shape drawn from its barbs, one undo step; Clear goes back.
    ASSERT_TRUE(designer->trace()) << designer->status().toStdString();
    EXPECT_FALSE(canvas->shape().empty());
    EXPECT_NE(featherShapeOf(doc->featherDesignsIn(nodes[0])[0].params), "");
    EXPECT_EQ(doc->undoText(), "Undo feather shape");
    ASSERT_TRUE(designer->clearShape());
    EXPECT_TRUE(canvas->shape().empty());
    AppActions::bindings(window).at("edit.undo").trigger(nullptr, false);
    EXPECT_FALSE(canvas->shape().empty()) << "an undo: the window follows";

    // A click on an empty canvas starts a feather; a handle dragged moves, the barbs following
    // as it goes and the edit landing (one undo step) when released.
    ASSERT_TRUE(designer->clearShape());
    const QPointF middle(canvas->width() / 2.0, canvas->height() / 2.0);
    mouse(canvas, QEvent::MouseButtonPress, middle);
    mouse(canvas, QEvent::MouseButtonRelease, middle);
    ASSERT_FALSE(canvas->shape().empty());
    const FeatherShape started = canvas->shape();
    ASSERT_GE(started.right.size(), 3u);
    const QPointF handle = canvas->toScreen({started.right[1][0], started.right[1][1]});
    const QPointF wider = handle + QPointF(40.0, 0.0);
    const std::size_t undoBefore = doc->undoIndex();
    mouse(canvas, QEvent::MouseButtonPress, handle);
    mouse(canvas, QEvent::MouseMove, (handle + wider) / 2.0);
    mouse(canvas, QEvent::MouseMove, wider);
    EXPECT_GT(canvas->shape().right[1][1], started.right[1][1]);
    EXPECT_EQ(doc->undoIndex(), undoBefore) << "not while it drags";
    mouse(canvas, QEvent::MouseButtonRelease, wider);
    EXPECT_EQ(doc->undoIndex(), undoBefore + 1);
    const FeatherShape saved = featherShapeFromJson(featherShapeOf(doc->featherDesignsIn(nodes[0])[0].params));
    EXPECT_NEAR(saved.right[1][1], canvas->shape().right[1][1], 1e-4f);
    float tipMost = 0.0f;
    for (std::size_t i = 0; i < canvas->preview().lines.size(); ++i) {
        if (canvas->preview().kinds[i] == FeatherPreview::barb) tipMost = std::max(tipMost, std::abs(canvas->preview().lines[i].back()[1]));
    }
    EXPECT_GT(tipMost, started.right[1][1]) << "the barbs reach the wider outline";

    // The handle under the pointer is lit; Esc puts a drag back (no edit); Delete removes what is
    // under the pointer, as a right-click does.
    const QPointF moved = canvas->toScreen({canvas->shape().right[1][0], canvas->shape().right[1][1]});
    mouse(canvas, QEvent::MouseMove, moved);
    EXPECT_EQ(canvas->hovered().part, FeatherPart::outlinePoint);
    EXPECT_EQ(canvas->hovered().index, 1);
    const FeatherShape kept = canvas->shape();
    const std::size_t undoKept = doc->undoIndex();
    mouse(canvas, QEvent::MouseButtonPress, moved);
    mouse(canvas, QEvent::MouseMove, moved + QPointF(30.0, 30.0));
    EXPECT_TRUE(canvas->busy());
    QKeyEvent esc(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(canvas, &esc);
    EXPECT_FALSE(canvas->busy());
    EXPECT_EQ(canvas->shape().right, kept.right);
    mouse(canvas, QEvent::MouseButtonRelease, moved + QPointF(30.0, 30.0));
    EXPECT_EQ(doc->undoIndex(), undoKept) << "a drag put back is no edit";
    ASSERT_TRUE(canvas->removeAt({kept.right[1][0], kept.right[1][1]}));
    EXPECT_EQ(canvas->shape().right.size(), kept.right.size() - 1);
    EXPECT_EQ(doc->undoIndex(), undoKept + 1);
    EXPECT_FALSE(canvas->removeAt({0.5f, 0.9f})) << "nothing there";
    AppActions::bindings(window).at("edit.undo").trigger(nullptr, false);
    EXPECT_EQ(canvas->shape().right.size(), kept.right.size());

    // A notch added with the Notch tool is picked: the Notch width and depth sliders set its step
    // (one undo step on release).
    {
        designer->findChild<QToolButton*>(QStringLiteral("featherToolNotch"))->click();
        auto* width = designer->findChild<ValueSlider*>(QStringLiteral("featherNotchWidth"));
        ASSERT_NE(width, nullptr);
        EXPECT_TRUE(width->isHidden()) << "no notch picked";
        const FeatherPoint on = FeatherOutline(canvas->shape().right).pointAt(0.55f);
        const QPointF at = canvas->toScreen({on[0], on[1]});
        mouse(canvas, QEvent::MouseButtonPress, at);
        mouse(canvas, QEvent::MouseButtonRelease, at);
        ASSERT_EQ(canvas->shape().notches.size(), 1u);
        EXPECT_EQ(canvas->pickedNotch(), 0);
        EXPECT_FALSE(width->isHidden());
        const std::size_t before = doc->undoIndex();
        ASSERT_TRUE(canvas->setNotchWidth(0.12f, false));  // (a drag: shown, not set)
        EXPECT_EQ(doc->undoIndex(), before);
        ASSERT_TRUE(canvas->setNotchWidth(0.0f, true));
        EXPECT_EQ(doc->undoIndex(), before + 1);
        EXPECT_EQ(featherShapeFromJson(featherShapeOf(doc->featherDesignsIn(nodes[0])[0].params)).notches[0].width, 0.0f);
        EXPECT_EQ(width->value(), 0.0);
        auto* depth = designer->findChild<ValueSlider*>(QStringLiteral("featherNotchDepth"));
        ASSERT_NE(depth, nullptr);
        EXPECT_FALSE(depth->isHidden());
        ASSERT_TRUE(canvas->setNotchDepth(0.6f, true));
        EXPECT_EQ(featherShapeFromJson(featherShapeOf(doc->featherDesignsIn(nodes[0])[0].params)).notches[0].depth, 0.6f);
        EXPECT_DOUBLE_EQ(depth->value(), static_cast<double>(0.6f));
        ASSERT_TRUE(canvas->removeAt({on[0], on[1]}));
        EXPECT_EQ(canvas->pickedNotch(), -1);
        // The curves along the shaft are parts too, each a ramp editor with the design's curve.
        for (const char* curve : {"angleProfile", "curlProfile", "lengthProfile", "shaftWidthProfile"}) {
            auto* ramp = designer->findChild<RampEditor*>(QStringLiteral("featherPart_") + QString::fromLatin1(curve));
            ASSERT_NE(ramp, nullptr) << curve;
            EXPECT_GE(ramp->keyCount(), 2u) << curve;
        }
        designer->findChild<QToolButton*>(QStringLiteral("featherToolOutline"))->click();
    }

    // A flow line drawn out from the shaft; Mirror off draws the left on its own.
    designer->findChild<QToolButton*>(QStringLiteral("featherToolFlow"))->click();
    const QPointF from = canvas->toScreen({0.5f, 0.0f}), to = canvas->toScreen({0.75f, 0.2f});
    mouse(canvas, QEvent::MouseButtonPress, from);
    for (int k = 1; k <= 8; ++k) mouse(canvas, QEvent::MouseMove, from + (to - from) * (k / 8.0));
    mouse(canvas, QEvent::MouseButtonRelease, to);
    EXPECT_EQ(canvas->shape().flow.size(), 1u);
    ASSERT_TRUE(designer->setMirror(false));
    EXPECT_FALSE(featherShapeMirrored(canvas->shape()));
    EXPECT_FALSE(designer->findChild<QCheckBox*>(QStringLiteral("featherMirror"))->isChecked());

    // The designs: one added from a preset (the next ID), renamed, its share set, removed.
    ASSERT_TRUE(designer->addDesign(QStringLiteral("flight"))) << designer->status().toStdString();
    ASSERT_EQ(designer->designs().size(), 3u);
    EXPECT_EQ(designer->designs()[static_cast<std::size_t>(designer->selectedDesign())].name, "flight");
    EXPECT_EQ(designer->designs()[2].id, 3);
    ASSERT_TRUE(designer->renameDesign(QStringLiteral("primary")));
    EXPECT_EQ(designer->designs()[2].name, "primary");
    ASSERT_TRUE(designer->setShare(2.5));
    EXPECT_DOUBLE_EQ(doc->featherDesignsIn(nodes[0])[2].weight, 2.5);
    // Painted where it grows: its map (primaryMap) made black (a design over the base: nowhere
    // yet), a Map node of it wired into the node's map3, the node picking by the designs' maps.
    ASSERT_TRUE(designer->paintDesign()) << designer->status().toStdString();
    {
        const PaintedMap* map = doc->map("primaryMap");
        ASSERT_NE(map, nullptr);
        EXPECT_EQ(map->kind, "vertices");
        std::string pickBy, mapNode;
        double weight = 0.0;
        for (const auto& n : doc->graph().value("nodes", nlohmann::json::array())) {
            const nlohmann::json params = n.value("params", nlohmann::json::object());
            if (n.value("name", std::string()) == nodes[0]) {
                pickBy = params.value("pickBy", std::string());
                weight = params.value("map3", 0.0);
            }
            if (n.value("type", std::string()) == "Map" && params.value("name", std::string()) == "primaryMap") mapNode = n.value("name", std::string());
        }
        EXPECT_EQ(pickBy, "maps");
        EXPECT_EQ(weight, 1.0) << "the map alone says where it grows";
        ASSERT_FALSE(mapNode.empty());
        bool wired = false;
        for (const auto& c : doc->graph().value("connections", nlohmann::json::array())) {
            wired = wired || (c.value("from", std::string()) == mapNode && c.value("to", std::string()) == nodes[0] &&
                              c.value("input", std::string()) == "map3");
        }
        EXPECT_TRUE(wired) << "a Map node wired into the design's map";
        // Picking by maps reads no shares: no Share slider.
        const QWidget* share = designer->findChild<QWidget*>(QStringLiteral("featherDesignShare"));
        ASSERT_NE(share, nullptr);
        EXPECT_TRUE(share->isHidden());
    }
    ASSERT_TRUE(designer->removeDesign());
    EXPECT_EQ(designer->designs().size(), 2u);
    ASSERT_TRUE(designer->pickDesign(1));
    EXPECT_EQ(designer->designs()[1].name, "down");

    // A plain feather made one's own part by part: + adds it, each control one undo step, Start
    // from sets them all from a preset (the drawing kept).
    ASSERT_TRUE(designer->addDesign()) << designer->status().toStdString();
    ASSERT_EQ(designer->designs().size(), 3u);
    const std::size_t plain = static_cast<std::size_t>(designer->selectedDesign());
    EXPECT_EQ(designer->designs()[plain].name, "feather");
    auto controlValue = [&](const std::string& control) {
        for (const FeatherDesignControl& c : featherDesignControls(doc->featherDesignsIn(nodes[0])[plain].params)) {
            if (c.name == control) return nlohmann::json::parse(c.value);
        }
        return nlohmann::json();
    };
    for (const char* group : {"Shaft", "Vane", "Down", "Afterfeather", "Color", "Underside", "Pattern", "Iridescence"}) {
        EXPECT_NE(designer->partBlock(QString::fromLatin1(group)), nullptr) << group;
    }
    auto* barbs = qobject_cast<ValueSlider*>(designer->partControl(QStringLiteral("count")));
    ASSERT_NE(barbs, nullptr);
    EXPECT_EQ(barbs->value(), controlValue("count").get<double>());
    ASSERT_TRUE(designer->setPart(QStringLiteral("count"), QStringLiteral("24"))) << designer->status().toStdString();
    EXPECT_EQ(controlValue("count"), nlohmann::json(24));
    EXPECT_EQ(qobject_cast<ValueSlider*>(designer->partControl(QStringLiteral("count")))->value(), 24.0);
    ASSERT_TRUE(designer->setPart(QStringLiteral("fluffCount"), QStringLiteral("10")));
    ASSERT_TRUE(designer->setPart(QStringLiteral("pattern"), QStringLiteral("\"bars\"")));
    EXPECT_EQ(qobject_cast<QComboBox*>(designer->partControl(QStringLiteral("pattern")))->currentText(), QStringLiteral("bars"));
    EXPECT_FALSE(designer->setPart(QStringLiteral("pattern"), QStringLiteral("\"stripes\""))) << "not one of its choices";
    AppActions::bindings(window).at("edit.undo").trigger(nullptr, false);
    EXPECT_EQ(controlValue("pattern"), nlohmann::json("none"));
    EXPECT_EQ(controlValue("fluffCount"), nlohmann::json(10));
    // Started from the flight feather: its values, the drawing it had.
    ASSERT_TRUE(designer->trace());
    const std::string drawn = featherShapeOf(doc->featherDesignsIn(nodes[0])[plain].params);
    ASSERT_FALSE(drawn.empty());
    ASSERT_TRUE(designer->startFrom(QStringLiteral("flight"))) << designer->status().toStdString();
    EXPECT_EQ(featherShapeOf(doc->featherDesignsIn(nodes[0])[plain].params), drawn);
    EXPECT_EQ(controlValue("fluffCount"), nlohmann::json(0));
    EXPECT_GT(controlValue("asymmetry").get<double>(), 0.0);
    EXPECT_EQ(designer->designs()[plain].name, "feather");
    EXPECT_FALSE(designer->startFrom(QStringLiteral("nothing")));

    if (const char* grab = std::getenv("GROOMLAB_APP_GRAB")) {  // a picture of the window to look at
        ASSERT_TRUE(designer->pickDesign(0));
        FeatherShape shape = canvas->shape();
        addFeatherNotch(shape, 1, 0.62f);
        setFeatherNotchWidth(shape, 0, 0.08f);
        setFeatherDown(shape, 0.22f);
        ASSERT_TRUE(designer->setShape(shape));
        QCoreApplication::processEvents();
        designer->grab().save(QString::fromUtf8(grab) + QStringLiteral("/feather_designer_app.png"));
        // The Notch tool, the notch picked: its width under the canvas.
        designer->findChild<QToolButton*>(QStringLiteral("featherToolNotch"))->click();
        canvas->setPickedNotch(0);
        for (int k = 0; k < 3; ++k) QCoreApplication::processEvents();
        designer->grab().save(QString::fromUtf8(grab) + QStringLiteral("/feather_designer_notch.png"));
        designer->findChild<QToolButton*>(QStringLiteral("featherToolOutline"))->click();
        // A colored design, its shape traced from its barbs, its parts open.
        ASSERT_TRUE(designer->addDesign());
        ASSERT_TRUE(designer->startFrom(QStringLiteral("barred")));
        ASSERT_TRUE(designer->trace());
        designer->partBlock(QStringLiteral("Pattern"))->setFolded(false);
        for (int k = 0; k < 6; ++k) QCoreApplication::processEvents();  // (each layout level posts the next)
        designer->grab().save(QString::fromUtf8(grab) + QStringLiteral("/feather_designer_barred.png"));
        // Its parts: the column scrolled down to them.
        auto* side = designer->findChild<QScrollArea*>(QStringLiteral("featherDesignerSide"));
        ASSERT_NE(side, nullptr);
        side->verticalScrollBar()->setValue(designer->partBlock(QStringLiteral("Vane"))->mapTo(side->widget(), QPoint(0, 0)).y() - 8);
        for (int k = 0; k < 3; ++k) QCoreApplication::processEvents();
        designer->grab().save(QString::fromUtf8(grab) + QStringLiteral("/feather_designer_parts.png"));
    }
}

}  // namespace
}  // namespace groomlab::app
