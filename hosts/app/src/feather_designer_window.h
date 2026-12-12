// SPDX-License-Identifier: Apache-2.0
#pragma once

// GroomLab > Feather Designer... (issue 178): a feather drawn flat, its barbs growing live inside
// the drawing, a window of its own, never modal. It edits the designs of the graph's Feather
// Designs nodes (feather_designs.h, made by Add > Feathers): each design a feather the shafts
// carrying its ID grow.
//
// Left, the canvas: the shaft up the middle (root at the bottom), the picked design's barbs as it
// grows them on one shaft, and its drawn shape over them (feather_designer.h holds what a press
// hits and every edit, so Maya's and Blender's canvases edit alike): the vanes' outlines (drag a
// handle; Outline: click the outline to add one, right-click a handle to remove it), flow lines
// (Flow: draw a stroke out from the shaft; right-click one to remove it), notches (Notch: click
// the outline where the vane steps narrower out to the tip; the wheel over one lengthens its
// step; right-click removes it) and the down zone's line
// (Down: click or drag it). Mirror draws one vane for both. Trace draws the shape from the barbs
// the design's params grow; Clear goes back to those params. Every drag shows its barbs as it
// goes and is one undo step when released; Esc puts a drag back. Delete (or Backspace) removes
// what is under the pointer, as a right-click does; the part under it is lit. Ctrl+Z and
// Ctrl+Shift+Z in the window are the main window's Undo and Redo.
//
// Right: the Grow Feathers node, its designs (+ adds a plain feather, Remove), the picked
// design's name and share of the shafts, and its parts: every design is the same feather
// (feather_designs.h featherDesignControls), its shaft, vane, down, afterfeather, color, pattern
// and iridescence each a block of controls. Start from sets them all from a feather preset, the
// drawing kept. A slider's drag shows its barbs as it goes and is one undo step when released.

#include <string>
#include <vector>

#include <QPointF>
#include <QString>
#include <QWidget>

#include "groomlab/feather_designer.h"
#include "groomlab/feather_designs.h"

class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QToolButton;
class QCheckBox;
class QVBoxLayout;

namespace groomlab::app {

class CardBlock;
class ColorEditor;
class RampEditor;
class MainWindow;
class ValueSlider;

// The canvas: the preview's barbs under the shape's handles.
class FeatherCanvas : public QWidget {
    Q_OBJECT
public:
    enum class Tool { outline, flow, notch, down };

    explicit FeatherCanvas(QWidget* parent = nullptr);
    // The shape shown and edited (not while a drag runs), the barbs under it, whether it edits.
    void setShape(const FeatherShape& shape);
    void setPreview(FeatherPreview preview);
    void setEditable(bool editable);
    void setTool(Tool tool);
    Tool tool() const { return tool_; }
    const FeatherShape& shape() const { return shape_; }
    const FeatherPreview& preview() const { return preview_; }
    bool busy() const { return drag_.part != FeatherPart::none || stroking_; }
    const FeatherHit& hovered() const { return hover_; }
    // What is at `at` (canvas space) removed, as a right-click there does: one undo step. False:
    // nothing there to remove.
    bool removeAt(const CanvasPoint& at);
    // A drag going on put back as it was before the press (Esc). False: none going on.
    bool cancelDrag();
    // The notch last pressed or added (-1 none): the one the Notch width and depth sliders set. Its width or depth
    // set while a slider drags (`done` false: shown, the barbs following) and when it lets go (one
    // undo step).
    int pickedNotch() const { return pickedNotch_; }
    void setPickedNotch(int notch);
    bool setNotchWidth(float width, bool done);
    bool setNotchDepth(float depth, bool done);

    // Canvas space (feather_designer.h) to widget pixels and back; pixels a canvas unit.
    QPointF toScreen(const CanvasPoint& p) const;
    CanvasPoint fromScreen(const QPointF& at) const;
    double scale() const;

    QSize sizeHint() const override { return {460, 600}; }

signals:
    void edited(const groomlab::FeatherShape& shape);     // while a drag runs (the barbs follow)
    void committed(const groomlab::FeatherShape& shape);  // an edit settled: one undo step
    void notchPicked(int notch);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    void setHover(const FeatherHit& hit);
    float reach() const;  // a press's reach, canvas units
    void frame();         // the view fitted to the shape and the barbs

    FeatherShape shape_;
    FeatherPreview preview_;
    Tool tool_ = Tool::outline;
    bool editable_ = false;
    FeatherHit drag_;   // what a drag moves (part none: no drag)
    FeatherHit hover_;  // what is under the pointer (lit)
    FeatherShape before_;  // the shape when the press came (Esc puts it back)
    bool moved_ = false;
    bool stroking_ = false;
    std::vector<CanvasPoint> stroke_;
    float halfWidth_ = 0.5f;  // the canvas' x reaches -halfWidth_..halfWidth_
    int pickedNotch_ = -1;
};

class FeatherDesignerWindow : public QWidget {
    Q_OBJECT
public:
    explicit FeatherDesignerWindow(MainWindow* main, QWidget* parent = nullptr);

    // Filled again from the document (its graph changed, another groom picked): the node and
    // design picked stay when they still are.
    void refresh();

    // What its controls do (scripts and tests call them too). Each returns false (and says why in
    // the status line) when it cannot.
    bool pickNode(const QString& node);
    bool pickDesign(int index);
    bool setShape(const FeatherShape& shape);  // the picked design's drawn shape (empty: its params shape it)
    bool trace();                              // the shape drawn from the barbs its params grow
    bool clearShape();
    bool setMirror(bool mirrored);
    bool addDesign(const QString& preset = {});  // a feathers_<preset> design ("": a plain one), the next ID
    bool removeDesign();
    bool renameDesign(const QString& name);
    bool setShare(double share);
    // The Paint brush on the picked design's map (the node picking by maps): where it grows, over
    // the designs before it in the list, under the ones after; Ctrl paints it away.
    bool paintDesign();
    // The picked design's control `control` (featherDesignControls' name) set to `valueJson`; its
    // values all from feather preset `preset`, its drawing kept.
    bool setPart(const QString& control, const QString& valueJson);
    bool startFrom(const QString& preset);
    // The control's widget in the parts (a ValueSlider, QCheckBox, QComboBox or ColorEditor; null:
    // none); the parts' block of `group`.
    QWidget* partControl(const QString& control) const;
    CardBlock* partBlock(const QString& group) const;

    QString node() const { return node_; }
    int selectedDesign() const { return selected_; }
    const std::vector<FeatherDesignSlot>& designs() const { return designs_; }
    FeatherCanvas* canvas() const { return canvas_; }
    QString status() const;

private:
    void fillDesign();      // the picked design's box and the canvas
    void showPreview(const FeatherShape& shape);
    void fillParts();  // the parts' controls from the picked design (built when the controls change)
    void buildParts(const std::vector<FeatherDesignControl>& controls);
    void previewPart(const std::string& control, const std::string& valueJson);  // a drag's barbs
    void say(const QString& text);

    MainWindow* main_;
    FeatherCanvas* canvas_ = nullptr;
    QComboBox* nodes_ = nullptr;
    QListWidget* list_ = nullptr;
    QWidget* empty_ = nullptr;
    QWidget* item_ = nullptr;
    QLineEdit* name_ = nullptr;
    ValueSlider* share_ = nullptr;
    QLabel* id_ = nullptr;
    QCheckBox* mirror_ = nullptr;
    QComboBox* startFrom_ = nullptr;
    QWidget* parts_ = nullptr;   // the part blocks
    QVBoxLayout* partColumn_ = nullptr;
    QLabel* partsHint_ = nullptr;  // a design of its own graph: no parts
    struct PartField {
        std::string name, kind;
        std::vector<std::string> choices;
        ValueSlider* slider = nullptr;
        QCheckBox* check = nullptr;
        QComboBox* combo = nullptr;
        ColorEditor* color = nullptr;
        RampEditor* ramp = nullptr;
    };
    std::vector<PartField> fields_;
    static QWidget* partWidget(const PartField& field);
    std::vector<CardBlock*> partBlocks_;
    QLabel* hint_ = nullptr;
    ValueSlider* notchWidth_ = nullptr;  // the picked notch's step length and depth (the Notch tool)
    ValueSlider* notchDepth_ = nullptr;
    void fillNotchWidth();
    QLabel* status_ = nullptr;
    std::vector<QToolButton*> tools_;
    QString node_;
    std::vector<FeatherDesignSlot> designs_;
    bool byMaps_ = false;  // the node picks by the designs' maps: no Share
    float shaftLength_ = 1.0f;  // the node's shafts' (the preview grows on one this long)
    int selected_ = -1;
    bool filling_ = false;
};

}  // namespace groomlab::app
