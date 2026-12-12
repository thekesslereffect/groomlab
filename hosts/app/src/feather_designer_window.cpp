// SPDX-License-Identifier: Apache-2.0
#include "feather_designer_window.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <sstream>

#include <nlohmann/json.hpp>

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QCursor>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>

#include "card_parts.h"
#include "glass.h"
#include "graph_presets.h"
#include "groom_document.h"
#include "groomlab/color.h"
#include "groomlab/presets.h"
#include "main_window.h"
#include "param_editors.h"
#include "theme.h"

namespace groomlab::app {

namespace {

constexpr float kAlongBelow = 0.06f;  // canvas room under the shaft's root and over its tip
constexpr float kAlongAbove = 1.12f;
constexpr double kReachPixels = 8.0;

QColor fromLinear(const std::array<float, 3>& c) {
    auto v = [](float x) { return static_cast<int>(std::lround(255.0f * std::clamp(groomlab::linearToSrgb(std::max(x, 0.0f)), 0.0f, 1.0f))); };
    return {v(c[0]), v(c[1]), v(c[2])};
}

QString toolHint(FeatherCanvas::Tool tool) {
    switch (tool) {
        case FeatherCanvas::Tool::outline:
            return QObject::tr("Drag a handle to shape the vane; click the outline to add a handle, right-click one to remove it. "
                               "On an empty canvas, a click starts a feather to shape.");
        case FeatherCanvas::Tool::flow:
            return QObject::tr("Draw a stroke out from the shaft: the barbs near it bend along it. Right-click a flow line to remove it.");
        case FeatherCanvas::Tool::notch:
            return QObject::tr("Click the outline where the vane steps narrower out to the tip (a wingtip feather's notch); drag it along, "
                               "Notch width (or the wheel over it) sets how long the step runs, Notch depth how much narrower; "
                               "right-click removes it.");
        case FeatherCanvas::Tool::down:
            return QObject::tr("Click or drag where the down ends: the soft fluff from the root up to the line. Right-click it for none.");
    }
    return {};
}

}  // namespace

// ---- The canvas ---------------------------------------------------------------------------------

FeatherCanvas::FeatherCanvas(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("featherCanvas"));
    setMinimumSize(280, 360);
    setMouseTracking(true);
    setFocusPolicy(Qt::ClickFocus);  // (a press: Esc and Delete come here)
}

void FeatherCanvas::setHover(const FeatherHit& hit) {
    if (hit.part == hover_.part && hit.side == hover_.side && hit.index == hover_.index && hit.point == hover_.point) return;
    hover_ = hit;
    update();
}

void FeatherCanvas::leaveEvent(QEvent*) {
    if (!busy()) setHover({});
}

bool FeatherCanvas::removeAt(const CanvasPoint& at) {
    if (!editable_ || busy() || shape_.empty()) return false;
    const FeatherHit hit = featherShapeHit(shape_, at, reach());
    bool changed = true;
    switch (hit.part) {
        case FeatherPart::outlinePoint: changed = removeFeatherOutlinePoint(shape_, hit.side, hit.index); break;
        case FeatherPart::flowPoint: removeFeatherFlowLine(shape_, hit.index); break;
        case FeatherPart::notch: removeFeatherNotch(shape_, hit.index); break;
        case FeatherPart::down: setFeatherDown(shape_, 0.0f); break;
        default: changed = false;
    }
    if (!changed) return false;
    setHover({});
    update();
    emit committed(shape_);
    return true;
}

bool FeatherCanvas::cancelDrag() {
    if (!busy()) return false;
    drag_ = {};
    moved_ = false;
    stroking_ = false;
    stroke_.clear();
    shape_ = before_;
    frame();
    update();
    emit edited(shape_);  // (the barbs as they were)
    return true;
}

void FeatherCanvas::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape && cancelDrag()) return;
    if ((event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace) && underMouse() &&
        removeAt(fromScreen(mapFromGlobal(QCursor::pos())))) {
        return;
    }
    QWidget::keyPressEvent(event);
}

void FeatherCanvas::setShape(const FeatherShape& shape) {
    if (busy()) return;
    shape_ = shape;
    if (pickedNotch_ >= static_cast<int>(shape_.notches.size())) setPickedNotch(-1);
    frame();
    update();
}

void FeatherCanvas::setPreview(FeatherPreview preview) {
    preview_ = std::move(preview);
    if (!busy()) frame();
    update();
}

void FeatherCanvas::setEditable(bool editable) {
    editable_ = editable;
    update();
}

void FeatherCanvas::setPickedNotch(int notch) {
    if (notch < -1 || notch >= static_cast<int>(shape_.notches.size())) notch = -1;
    if (notch == pickedNotch_) return;
    pickedNotch_ = notch;
    update();
    emit notchPicked(notch);
}

bool FeatherCanvas::setNotchWidth(float width, bool done) {
    if (!editable_ || pickedNotch_ < 0 || pickedNotch_ >= static_cast<int>(shape_.notches.size())) return false;
    setFeatherNotchWidth(shape_, pickedNotch_, width);
    update();
    if (done) emit committed(shape_);
    else emit edited(shape_);
    return true;
}

bool FeatherCanvas::setNotchDepth(float depth, bool done) {
    if (!editable_ || pickedNotch_ < 0 || pickedNotch_ >= static_cast<int>(shape_.notches.size())) return false;
    setFeatherNotchDepth(shape_, pickedNotch_, depth);
    update();
    if (done) emit committed(shape_);
    else emit edited(shape_);
    return true;
}

void FeatherCanvas::setTool(Tool tool) {
    tool_ = tool;
    update();
}

void FeatherCanvas::frame() {
    float wide = 0.2f;
    for (const int s : {-1, 1}) {
        for (const FeatherPoint& p : shape_.outline(s)) wide = std::max(wide, p[1]);
    }
    for (const std::vector<CanvasPoint>& line : preview_.lines) {
        for (const CanvasPoint& p : line) wide = std::max(wide, std::min(std::abs(p[1]), 1.5f));
    }
    halfWidth_ = 1.15f * wide;
}

double FeatherCanvas::scale() const {
    const double across = width() / (2.0 * halfWidth_);
    const double along = height() / static_cast<double>(kAlongAbove + kAlongBelow);
    return std::max(1.0, std::min(across, along));
}

QPointF FeatherCanvas::toScreen(const CanvasPoint& p) const {
    const double s = scale();
    const double bottom = height() / 2.0 + 0.5 * (kAlongAbove - kAlongBelow) * s;  // along 0
    return {width() / 2.0 + p[1] * s, bottom - p[0] * s};
}

CanvasPoint FeatherCanvas::fromScreen(const QPointF& at) const {
    const double s = scale();
    const double bottom = height() / 2.0 + 0.5 * (kAlongAbove - kAlongBelow) * s;
    return {static_cast<float>((bottom - at.y()) / s), static_cast<float>((at.x() - width() / 2.0) / s)};
}

float FeatherCanvas::reach() const { return static_cast<float>(kReachPixels / scale()); }

void FeatherCanvas::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    // A colored design on a mid gray (dark and pale barbs both read); else the sunken tone.
    p.fillRect(rect(), preview_.colors.empty() ? theme::sunken() : QColor(96, 98, 104));

    // The barbs as the design grows them.
    const QColor barb = theme::textDim(), down = theme::textMuted(), shaft = theme::text();
    for (std::size_t i = 0; i < preview_.lines.size(); ++i) {
        const std::vector<CanvasPoint>& line = preview_.lines[i];
        const FeatherPreview::Kind kind = i < preview_.kinds.size() ? preview_.kinds[i] : FeatherPreview::barb;
        const bool colored = i < preview_.colors.size() && preview_.colors[i].size() == line.size();
        const double width = kind == FeatherPreview::shaft ? 2.2 : 1.0;
        for (std::size_t j = 1; j < line.size(); ++j) {
            QColor c = colored ? fromLinear(preview_.colors[i][j]) : kind == FeatherPreview::shaft ? shaft : kind == FeatherPreview::down ? down : barb;
            if (kind == FeatherPreview::down) c.setAlpha(150);
            p.setPen(QPen(c, width, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(toScreen(line[j - 1]), toScreen(line[j]));
        }
    }
    if (preview_.lines.empty()) {  // no barbs to show: the shaft alone
        p.setPen(QPen(shaft, 2.2, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(toScreen({0.0f, 0.0f}), toScreen({1.0f, 0.0f}));
    }

    // The drawn shape over them.
    const QColor outline = theme::red(), flow = theme::blue(), notch = theme::yellow();
    const QColor handleFill = theme::uiColor("panel");
    if (!shape_.empty()) {
        for (const int s : {-1, 1}) {
            const std::vector<FeatherPoint> curve = FeatherOutline(shape_.outline(s)).curve();
            if (curve.size() < 2) continue;
            QPainterPath path(toScreen({curve[0][0], curve[0][1] * s}));
            for (std::size_t i = 1; i < curve.size(); ++i) path.lineTo(toScreen({curve[i][0], curve[i][1] * static_cast<float>(s)}));
            p.setPen(QPen(outline, 1.6, Qt::DashLine));
            p.setBrush(Qt::NoBrush);
            p.drawPath(path);
            // Its handles: filled where drawn, hollow on a mirrored image.
            const bool drawn = (s < 0 ? shape_.left : shape_.right).size() >= 2;
            p.setPen(QPen(outline, 1.4));
            p.setBrush(drawn ? QBrush(outline) : QBrush(handleFill));
            const std::vector<FeatherPoint>& handles = shape_.outline(s);
            for (std::size_t k = 0; k < handles.size(); ++k) {
                const FeatherPoint& h = handles[k];
                // The handle under the pointer, or dragged, a size up (a mirrored image's lit with its own).
                const FeatherHit& lit = drag_.part != FeatherPart::none ? drag_ : hover_;
                const bool on = lit.part == FeatherPart::outlinePoint && lit.index == static_cast<int>(k) &&
                                (lit.side == s || (!drawn && lit.side == -s));
                const double r = on ? 6.0 : 4.5;
                p.drawEllipse(toScreen({h[0], h[1] * static_cast<float>(s)}), r, r);
            }
        }
        const FeatherHit& lit = drag_.part != FeatherPart::none ? drag_ : hover_;
        for (std::size_t li = 0; li < shape_.flow.size(); ++li) {
            const FeatherFlow& line = shape_.flow[li];
            if (line.points.size() < 2) continue;
            const bool on = lit.part == FeatherPart::flowPoint && lit.index == static_cast<int>(li);
            const float sign = line.side < 0 ? -1.0f : 1.0f;
            // The smooth curve the barbs run along, through its points.
            const std::vector<FeatherPoint> curve = featherFlowCurve(line);
            if (curve.size() < 2) continue;
            QPainterPath path(toScreen({curve[0][0], curve[0][1] * sign}));
            for (std::size_t i = 1; i < curve.size(); ++i) path.lineTo(toScreen({curve[i][0], curve[i][1] * sign}));
            p.setPen(QPen(flow, on ? 3.0 : 2.0));
            p.setBrush(Qt::NoBrush);
            p.drawPath(path);
            p.setBrush(flow);
            for (const FeatherPoint& q : line.points) p.drawEllipse(toScreen({q[0], q[1] * sign}), on ? 5.0 : 3.5, on ? 5.0 : 3.5);
        }
        for (std::size_t ni = 0; ni < shape_.notches.size(); ++ni) {
            const FeatherNotch& n = shape_.notches[ni];
            const bool on = (lit.part == FeatherPart::notch && lit.index == static_cast<int>(ni)) ||
                            (tool_ == Tool::notch && pickedNotch_ == static_cast<int>(ni));
            const int s = n.side < 0 ? -1 : 1;
            // A dot where it sits on the outline, a tick across the outline where its gap starts and ends.
            const FeatherOutline curve(shape_.outline(s));
            auto onScreen = [&](float share) {
                const FeatherPoint q = curve.pointAt(std::clamp(share, 0.0f, 1.0f));
                return toScreen({q[0], q[1] * static_cast<float>(s)});
            };
            p.setPen(QPen(notch, on ? 2.6 : 1.8, Qt::SolidLine, Qt::RoundCap));
            for (const float edge : {n.at - 0.5f * n.width, n.at + 0.5f * n.width}) {
                const QPointF e = onScreen(edge), ahead = onScreen(edge + 0.01f), behind = onScreen(edge - 0.01f);
                QPointF across(behind.y() - ahead.y(), ahead.x() - behind.x());
                const double length = std::hypot(across.x(), across.y());
                if (length < 1e-6) continue;
                across *= (on ? 8.0 : 6.0) / length;
                p.drawLine(e - across, e + across);
            }
            p.setPen(QPen(handleFill, 1.4));
            p.setBrush(notch);
            const double r = on ? 6.0 : 4.5;
            p.drawEllipse(onScreen(n.at), r, r);
        }
        if (shape_.down > 0.0f) {
            p.setPen(QPen(lit.part == FeatherPart::down ? theme::text() : theme::textSoft(), lit.part == FeatherPart::down ? 2.2 : 1.4,
                          Qt::DashDotLine));
            p.drawLine(toScreen({shape_.down, -halfWidth_}), toScreen({shape_.down, halfWidth_}));
        }
    }
    if (stroking_ && stroke_.size() > 1) {
        p.setPen(QPen(flow, 2.0, Qt::DotLine));
        for (std::size_t i = 1; i < stroke_.size(); ++i) p.drawLine(toScreen(stroke_[i - 1]), toScreen(stroke_[i]));
    }
    if (shape_.empty() && editable_) {
        p.setPen(theme::textMuted());
        p.drawText(rect().adjusted(12, 10, -12, -10), Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap,
                   tr("Grown from the design's params. Click with Outline to draw its shape, or Trace the barbs."));
    }
}

void FeatherCanvas::mousePressEvent(QMouseEvent* event) {
    if (!editable_) return;
    const CanvasPoint at = fromScreen(event->position());
    const FeatherHit hit = featherShapeHit(shape_, at, reach());
    if (event->button() == Qt::RightButton) {
        if (busy()) {
            cancelDrag();  // (a right-click during a drag puts it back, as Esc)
        } else {
            removeAt(at);
        }
        return;
    }
    drag_ = {};
    moved_ = false;
    before_ = shape_;
    if (event->button() != Qt::LeftButton) return;
    if (shape_.empty()) {
        if (tool_ != Tool::outline) return;
        shape_ = starterFeatherShape();
        frame();
        update();
        emit committed(shape_);
        return;
    }
    switch (hit.part) {
        case FeatherPart::outlinePoint:
        case FeatherPart::flowPoint:
        case FeatherPart::notch:
        case FeatherPart::down:
            drag_ = hit;
            if (hit.part == FeatherPart::notch) setPickedNotch(hit.index);
            return;
        case FeatherPart::outlineSpan:
            if (tool_ == Tool::outline) {
                const std::size_t left = shape_.left.size();
                const int index = addFeatherOutlinePoint(shape_, hit.side, at);
                drag_ = {FeatherPart::outlinePoint, shape_.left.size() > left ? -1 : 1, index, -1, 0.0f};
                moved_ = true;  // (added: an edit even when not dragged)
                emit edited(shape_);
            } else if (tool_ == Tool::notch) {
                const int index = addFeatherNotch(shape_, hit.side, hit.share);
                drag_ = {FeatherPart::notch, hit.side < 0 ? -1 : 1, index, -1, hit.share};
                setPickedNotch(index);
                moved_ = true;
                emit edited(shape_);
            }
            break;
        default:
            if (tool_ == Tool::flow) {
                stroking_ = true;
                stroke_ = {at};
            } else if (tool_ == Tool::down) {
                setFeatherDown(shape_, at[0]);
                drag_ = {FeatherPart::down, 0, -1, -1, at[0]};
                moved_ = true;
                emit edited(shape_);
            }
    }
    update();
}

void FeatherCanvas::mouseMoveEvent(QMouseEvent* event) {
    const CanvasPoint at = fromScreen(event->position());
    if (stroking_) {
        stroke_.push_back(at);
        update();
        return;
    }
    if (drag_.part == FeatherPart::none) {
        if (editable_) {
            const FeatherHit hover = featherShapeHit(shape_, at, reach());
            setHover(hover);
            const bool handle = hover.part == FeatherPart::outlinePoint || hover.part == FeatherPart::flowPoint ||
                                hover.part == FeatherPart::notch || hover.part == FeatherPart::down;
            setCursor(handle ? Qt::SizeAllCursor : hover.part == FeatherPart::outlineSpan ? Qt::PointingHandCursor : Qt::CrossCursor);
        }
        return;
    }
    switch (drag_.part) {
        case FeatherPart::outlinePoint: moveFeatherOutlinePoint(shape_, drag_.side, drag_.index, at); break;
        case FeatherPart::flowPoint: moveFeatherFlowPoint(shape_, drag_.index, drag_.point, at); break;
        case FeatherPart::notch: moveFeatherNotch(shape_, drag_.index, featherOutlineShare(shape_, drag_.side, at)); break;
        case FeatherPart::down: setFeatherDown(shape_, at[0]); break;
        default: return;
    }
    moved_ = true;
    update();
    emit edited(shape_);
}

void FeatherCanvas::mouseReleaseEvent(QMouseEvent*) {
    if (stroking_) {
        stroking_ = false;
        const int line = addFeatherFlowLine(shape_, stroke_);
        stroke_.clear();
        update();
        if (line >= 0) emit committed(shape_);
        return;
    }
    const bool changed = drag_.part != FeatherPart::none && moved_;
    drag_ = {};
    moved_ = false;
    if (changed) emit committed(shape_);
}

void FeatherCanvas::wheelEvent(QWheelEvent* event) {
    const FeatherHit hit = editable_ ? featherShapeHit(shape_, fromScreen(event->position()), reach()) : FeatherHit{};
    if (hit.part != FeatherPart::notch || event->angleDelta().y() == 0) {
        event->ignore();
        return;
    }
    const float width = shape_.notches[static_cast<std::size_t>(hit.index)].width;
    setPickedNotch(hit.index);
    setFeatherNotchWidth(shape_, hit.index, width + (event->angleDelta().y() > 0 ? 0.01f : -0.01f));
    update();
    emit committed(shape_);
    event->accept();
}

// ---- The window --------------------------------------------------------------------------------

FeatherDesignerWindow::FeatherDesignerWindow(MainWindow* main, QWidget* parent) : QWidget(parent, Qt::Window), main_(main) {
    setObjectName(QStringLiteral("featherDesignerWindow"));
    setWindowTitle(tr("GroomLab Feather Designer"));
    resize(940, 680);
    filling_ = true;
    auto* outer = new QHBoxLayout(this);
    outer->setContentsMargins(10, 10, 10, 10);
    outer->setSpacing(10);
    auto chip = [this](const QString& text, const char* name, const QString& tip, std::function<void()> run) {
        QToolButton* b = makeChip(text, tip, this);
        b->setCheckable(false);
        b->setObjectName(QLatin1String(name));
        connect(b, &QToolButton::clicked, this, [run = std::move(run)] { run(); });
        return b;
    };

    // ---- The canvas (left): its tools over it, what the tool does under it.
    auto* left = new QVBoxLayout();
    left->setSpacing(6);
    auto* bar = new QHBoxLayout();
    bar->setSpacing(4);
    auto* group = new QButtonGroup(this);
    group->setExclusive(true);
    const std::pair<const char*, FeatherCanvas::Tool> tools[] = {{"Outline", FeatherCanvas::Tool::outline},
                                                                  {"Flow", FeatherCanvas::Tool::flow},
                                                                  {"Notch", FeatherCanvas::Tool::notch},
                                                                  {"Down", FeatherCanvas::Tool::down}};
    for (const auto& [text, tool] : tools) {
        QToolButton* b = makeChip(tr(text), toolHint(tool), this);
        b->setCheckable(true);
        b->setObjectName(QStringLiteral("featherTool%1").arg(QLatin1String(text)));
        group->addButton(b);
        const FeatherCanvas::Tool t = tool;
        connect(b, &QToolButton::clicked, this, [this, t] {
            canvas_->setTool(t);
            hint_->setText(toolHint(t));
            fillNotchWidth();
        });
        bar->addWidget(b);
        tools_.push_back(b);
    }
    tools_.front()->setChecked(true);
    bar->addStretch(1);
    mirror_ = new QCheckBox(tr("Mirror"));
    mirror_->setObjectName(QStringLiteral("featherMirror"));
    mirror_->setToolTip(tr("One vane drawn for both: the left mirrors the right (off: each drawn on its own, from a copy)"));
    connect(mirror_, &QCheckBox::toggled, this, [this](bool on) {
        if (!filling_) setMirror(on);
    });
    bar->addWidget(mirror_);
    bar->addWidget(chip(tr("Trace"), "featherTrace", tr("Draw the shape from the barbs the design's params grow"), [this] { trace(); }));
    bar->addWidget(chip(tr("Clear"), "featherClear", tr("No drawn shape: the design's params shape its barbs again"), [this] { clearShape(); }));
    left->addLayout(bar);
    canvas_ = new FeatherCanvas();
    connect(canvas_, &FeatherCanvas::edited, this, [this](const FeatherShape& shape) { showPreview(shape); });
    connect(canvas_, &FeatherCanvas::committed, this, [this](const FeatherShape& shape) { setShape(shape); });
    // The main window's Undo and Redo (Ctrl+Z, Ctrl+Shift+Z) work here too: its actions, this window's.
    if (main_->undo_) addAction(main_->undo_);
    if (main_->redo_) addAction(main_->redo_);
    left->addWidget(canvas_, 1);
    // The picked notch's step (the Notch tool): how long it runs along the outline, and how much
    // narrower the vane is past it.
    auto notchSlider = [&](const char* name, const QString& caption, double soft, double hard, const QString& tip,
                           bool (FeatherCanvas::*set)(float, bool)) {
        auto* slider = new ValueSlider(this);
        slider->setObjectName(QString::fromLatin1(name));
        slider->setCaption(caption);
        slider->setRange(0.0, soft);
        slider->setLimits(0.0, hard);
        slider->setDecimals(3);
        slider->setToolTip(tip);
        auto dragging = std::make_shared<bool>(false);
        connect(slider, &ValueSlider::pressed, this, [dragging] { *dragging = true; });
        connect(slider, &ValueSlider::released, this, [this, slider, set, dragging] {
            *dragging = false;
            if (!filling_) (canvas_->*set)(static_cast<float>(slider->value()), true);
        });
        connect(slider, &ValueSlider::valueChanged, this, [this, set, dragging](double v) {
            if (!filling_) (canvas_->*set)(static_cast<float>(v), !*dragging);
        });
        left->addWidget(slider);
        return slider;
    };
    notchWidth_ = notchSlider("featherNotchWidth", tr("Notch width"), 0.2, 0.5,
                              tr("How long the picked notch's step runs along the outline, a share of its length: 0 a sharp step (click a "
                                 "notch to pick it)"),
                              &FeatherCanvas::setNotchWidth);
    notchDepth_ = notchSlider("featherNotchDepth", tr("Notch depth"), 1.0, 1.0,
                              tr("How much narrower the vane is past the picked notch, a share of its barbs' length: 0 none"),
                              &FeatherCanvas::setNotchDepth);
    connect(canvas_, &FeatherCanvas::notchPicked, this, [this] { fillNotchWidth(); });
    hint_ = new QLabel(toolHint(FeatherCanvas::Tool::outline));
    hint_->setObjectName(QStringLiteral("featherHint"));
    hint_->setProperty("role", "hint");
    hint_->setWordWrap(true);
    left->addWidget(hint_);
    outer->addLayout(left, 3);

    // ---- The side column (right): the node, its designs, the picked design.
    auto* inner = new QWidget();
    // (Never squeezed under its natural height, which would shrink the part headers: the column
    // scrolls instead.)
    inner->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);
    auto* scroll = new FitScrollArea(inner, this);
    scroll->setObjectName(QStringLiteral("featherDesignerSide"));
    scroll->setMinimumWidth(280);
    scroll->setMaximumWidth(360);
    auto* side = new QVBoxLayout(inner);
    side->setContentsMargins(0, 0, 4, 0);
    side->setSpacing(10);
    auto row = [this](const QString& text, QWidget* control) { return fieldRow(this, new QLabel(text), control); };
    auto* title = new QLabel(tr("Feather Designer"));
    title->setProperty("role", "title");
    side->addWidget(title);

    auto* nodeBlock = new CardBlock(tr("Grow Feathers"), inner);
    nodes_ = new QComboBox();
    nodes_->setObjectName(QStringLiteral("featherDesignsNode"));
    nodes_->setToolTip(tr("The Grow Feathers node whose designs are drawn (Add > Feathers makes one)"));
    connect(nodes_, &QComboBox::currentIndexChanged, this, [this] {
        if (!filling_) pickNode(nodes_->currentText());
    });
    nodeBlock->rows()->addWidget(row(tr("Node"), nodes_));
    side->addWidget(nodeBlock);

    auto* designsBlock = new CardBlock(tr("Designs"), inner);
    auto glyph = [this, designsBlock](const char* icon, const char* name, const QString& tip, std::function<void()> run) {
        QToolButton* b = makeGlyph(QLatin1String(icon), tip, designsBlock);
        b->setObjectName(QLatin1String(name));
        connect(b, &QToolButton::clicked, this, [run = std::move(run)] { run(); });
        designsBlock->addAction(b);
    };
    glyph("plus", "featherDesignAdd", tr("Add a plain feather, the next ID: make it your own with its parts below (no feathers yet: grows them on the groom)"),
          [this] { addDesign(); });
    glyph("glyph_delete", "featherDesignRemove", tr("Remove this design (its shafts grow none)"), [this] { removeDesign(); });
    list_ = new QListWidget();
    list_->setObjectName(QStringLiteral("featherDesigns"));
    plainRows(list_);
    connect(list_, &QListWidget::currentRowChanged, this, [this](int r) {
        if (!filling_ && r >= 0) pickDesign(r);
    });
    designsBlock->rows()->addWidget(list_);
    {
        auto* empty = new QFrame(designsBlock);
        empty->setProperty("role", "emptyQuiet");
        auto* column = new QVBoxLayout(empty);
        column->setContentsMargins(4, 6, 4, 4);
        column->setSpacing(4);
        auto* t = new QLabel(tr("No feathers yet"), empty);
        t->setProperty("role", "emptyTitle");
        t->setAlignment(Qt::AlignCenter);
        column->addWidget(t);
        auto* text = new QLabel(tr("Click + to grow feathers on the groom: a Grow Feathers node, a Feather Design node wired into it for each design. They are drawn here."), empty);
        text->setProperty("role", "emptyText");
        text->setAlignment(Qt::AlignCenter);
        text->setWordWrap(true);
        column->addWidget(text);
        empty_ = empty;
        designsBlock->rows()->addWidget(empty_);
    }
    QVBoxLayout* itemRows = nullptr;
    auto* box = itemBox(designsBlock, &itemRows);
    box->setObjectName(QStringLiteral("featherDesignBox"));
    item_ = box;
    name_ = new QLineEdit();
    name_->setObjectName(QStringLiteral("featherDesignName"));
    name_->setToolTip(tr("The design's name: its Feather Design node's"));
    connect(name_, &QLineEdit::editingFinished, this, [this] {
        if (!filling_ && selected_ >= 0 && name_->text().trimmed().toStdString() != designs_[static_cast<std::size_t>(selected_)].name) {
            renameDesign(name_->text().trimmed());
        }
    });
    itemRows->addWidget(row(tr("Name"), name_));
    id_ = new QLabel();
    id_->setObjectName(QStringLiteral("featherDesignId"));
    id_->setProperty("role", "hint");
    id_->setToolTip(tr("The ID a shaft's featherDesign channel holds to grow this design"));
    itemRows->addWidget(id_);
    share_ = new ValueSlider(this);
    share_->setObjectName(QStringLiteral("featherDesignShare"));
    share_->setCaption(tr("Share"));
    share_->setRange(0.0, 5.0);
    share_->setLimits(0.0, 1000.0);
    share_->setDecimals(2);
    share_->setToolTip(tr("How many of the shafts the node picks for this design grow it, against the others' shares"));
    auto dragging = std::make_shared<bool>(false);
    connect(share_, &ValueSlider::pressed, this, [dragging] { *dragging = true; });
    connect(share_, &ValueSlider::released, this, [this, dragging] {
        *dragging = false;
        if (!filling_) setShare(share_->value());
    });
    connect(share_, &ValueSlider::valueChanged, this, [this, dragging] {
        if (!*dragging && !filling_) setShare(share_->value());
    });
    itemRows->addWidget(share_);
    {
        QToolButton* paint = makeChip(tr("Paint where it grows"),
                                      tr("Paint where this design grows on the groom (the node then picks by the designs' maps). "
                                         "The designs are layers in the list's order: the first is the base, everywhere until "
                                         "painted over; painting a design shows it over the ones before it and lowers the ones "
                                         "after. Ctrl paints it away."),
                                      this);
        paint->setObjectName(QStringLiteral("featherDesignPaint"));
        connect(paint, &QToolButton::clicked, this, [this] { paintDesign(); });
        itemRows->addWidget(paint);
    }
    startFrom_ = new QComboBox();
    startFrom_->setObjectName(QStringLiteral("featherDesignStartFrom"));
    startFrom_->setToolTip(tr("Set every part of this design from a feather preset (its drawing stays): a start to make it your own"));
    startFrom_->addItem(tr("Pick a feather..."));
    startFrom_->addItems(MainWindow::featherDesigns());
    connect(startFrom_, &QComboBox::activated, this, [this](int index) {
        if (filling_ || index <= 0) return;
        const QString preset = startFrom_->itemText(index);
        startFrom_->setCurrentIndex(0);
        startFrom(preset);
    });
    itemRows->addWidget(row(tr("Start from"), startFrom_));
    designsBlock->rows()->addWidget(item_);
    side->addWidget(designsBlock);

    // The picked design's parts, a block each (fillParts builds them).
    parts_ = new QWidget(inner);
    parts_->setObjectName(QStringLiteral("featherDesignParts"));
    partColumn_ = new QVBoxLayout(parts_);
    partColumn_->setContentsMargins(0, 0, 0, 0);
    partColumn_->setSpacing(10);
    side->addWidget(parts_);
    partsHint_ = new QLabel(tr("This design is a graph of its own: edit it in the Graph Editor (Start from makes it a feather "
                               "with parts)"),
                            inner);
    partsHint_->setObjectName(QStringLiteral("featherDesignPartsHint"));
    partsHint_->setProperty("role", "hint");
    partsHint_->setWordWrap(true);
    side->addWidget(partsHint_);

    status_ = new QLabel();
    status_->setObjectName(QStringLiteral("featherDesignerStatus"));
    status_->setWordWrap(true);
    status_->setProperty("role", "hint");
    status_->setVisible(false);
    side->addWidget(status_);
    side->addStretch(1);
    outer->addWidget(scroll, 2);
    setFont(theme::uiFont(13));
    setStyleSheet(theme::styleSheet() + QStringLiteral("QWidget#featherDesignerWindow { background: %1; } QLabel { color: %2; }")
                                            .arg(theme::uiColor("panel").name(), theme::text().name()));
    setAttribute(Qt::WA_StyledBackground, true);
    filling_ = false;
    refresh();
}

QString FeatherDesignerWindow::status() const { return status_->text(); }

void FeatherDesignerWindow::say(const QString& text) {
    status_->setText(text);
    status_->setVisible(!text.isEmpty());
}

void FeatherDesignerWindow::refresh() {
    if (canvas_->busy()) return;  // (a drag's own preview stays; the release refreshes)
    filling_ = true;
    GroomDocument* doc = main_->document();
    const std::vector<std::string> nodes = doc ? doc->featherDesignsNodes() : std::vector<std::string>{};
    nodes_->clear();
    for (const std::string& n : nodes) nodes_->addItem(QString::fromStdString(n));
    if (!nodes.empty() && std::find(nodes.begin(), nodes.end(), node_.toStdString()) == nodes.end()) node_ = QString::fromStdString(nodes.front());
    if (nodes.empty()) node_.clear();
    nodes_->setCurrentText(node_);
    const std::string picked = selected_ >= 0 && selected_ < static_cast<int>(designs_.size()) ? designs_[static_cast<std::size_t>(selected_)].name : "";
    FeatherDesignsSettings settings;
    designs_ = doc && !node_.isEmpty() ? doc->featherDesignsIn(node_.toStdString(), &settings) : std::vector<FeatherDesignSlot>{};
    byMaps_ = settings.pickBy == "maps";
    shaftLength_ = doc && !node_.isEmpty() ? static_cast<float>(doc->featherShaftLength(node_.toStdString())) : 1.0f;
    list_->clear();
    selected_ = designs_.empty() ? -1 : 0;
    for (std::size_t i = 0; i < designs_.size(); ++i) {
        list_->addItem(QStringLiteral("%1  %2").arg(designs_[i].id).arg(QString::fromStdString(designs_[i].name)));
        if (designs_[i].name == picked) selected_ = static_cast<int>(i);
    }
    if (selected_ >= 0) list_->setCurrentRow(selected_);
    const int rowHeight = std::max(18, list_->sizeHintForRow(0));
    list_->setFixedHeight(std::clamp(static_cast<int>(designs_.size()), 1, 8) * rowHeight + 2 * list_->frameWidth() + 4);  // its rows, no gap
    empty_->setVisible(nodes.empty());
    list_->setVisible(!nodes.empty());
    filling_ = false;
    fillDesign();
}

void FeatherDesignerWindow::fillDesign() {
    filling_ = true;
    const bool any = selected_ >= 0 && selected_ < static_cast<int>(designs_.size());
    item_->setVisible(any);
    canvas_->setEditable(any);
    FeatherShape shape;
    if (any) {
        const FeatherDesignSlot& d = designs_[static_cast<std::size_t>(selected_)];
        name_->setText(QString::fromStdString(d.name));
        id_->setText(tr("ID %1: the shafts whose featherDesign is %1 grow it").arg(d.id));
        share_->setValue(d.weight);
        share_->setVisible(!byMaps_);  // (picking by maps reads no shares)
        try {
            const std::string text = featherShapeOf(d.params);
            if (!text.empty()) shape = featherShapeFromJson(text);
        } catch (const std::exception& e) {
            say(tr("This design's drawn shape cannot be read: %1").arg(QString::fromUtf8(e.what())));
        }
    }
    mirror_->setChecked(shape.empty() || featherShapeMirrored(shape));
    mirror_->setEnabled(any && !shape.empty());
    canvas_->setShape(shape);
    filling_ = false;
    fillNotchWidth();
    fillParts();
    if (any) showPreview(shape);
    else canvas_->setPreview({});
}

void FeatherDesignerWindow::showPreview(const FeatherShape& shape) {
    if (selected_ < 0 || selected_ >= static_cast<int>(designs_.size())) return;
    FeatherPreview preview = featherDesignPreview(designs_[static_cast<std::size_t>(selected_)].params,
                                                  shape.empty() ? std::nullopt : std::optional<std::string>(featherShapeToJson(shape)),
                                                  shaftLength_);
    if (!preview.error.empty()) say(tr("The design grows nothing to show: %1").arg(QString::fromStdString(preview.error)));
    canvas_->setPreview(std::move(preview));
}

bool FeatherDesignerWindow::pickNode(const QString& node) {
    GroomDocument* doc = main_->document();
    const std::vector<std::string> nodes = doc ? doc->featherDesignsNodes() : std::vector<std::string>{};
    if (std::find(nodes.begin(), nodes.end(), node.toStdString()) == nodes.end()) {
        // A Feather Design node: the Grow Feathers node it is wired into, it picked.
        const std::string grower = doc ? doc->featherDesignGrower(node.toStdString()) : std::string();
        if (grower.empty()) {
            say(tr("No Grow Feathers node %1").arg(node));
            return false;
        }
        pickNode(QString::fromStdString(grower));
        for (std::size_t i = 0; i < designs_.size(); ++i) {
            if (designs_[i].name == node.toStdString()) pickDesign(static_cast<int>(i));
        }
        return true;
    }
    node_ = node;
    selected_ = -1;
    designs_.clear();
    refresh();
    return true;
}

bool FeatherDesignerWindow::pickDesign(int index) {
    if (index < 0 || index >= static_cast<int>(designs_.size())) return false;
    if (index != selected_) canvas_->setPickedNotch(-1);  // (another design's notches)
    selected_ = index;
    if (list_->currentRow() != index) {
        filling_ = true;
        list_->setCurrentRow(index);
        filling_ = false;
    }
    say({});
    fillDesign();
    return true;
}

bool FeatherDesignerWindow::setShape(const FeatherShape& shape) {
    GroomDocument* doc = main_->document();
    if (!doc || selected_ < 0 || selected_ >= static_cast<int>(designs_.size())) {
        say(tr("Pick a design to draw"));
        return false;
    }
    const std::string error = doc->setFeatherDesignShape(node_.toStdString(), designs_[static_cast<std::size_t>(selected_)].name,
                                                         shape.empty() ? std::string() : featherShapeToJson(shape));
    if (!error.empty()) {
        say(tr("Cannot shape the design: %1").arg(QString::fromStdString(error)));
        fillDesign();  // back to what it is
        return false;
    }
    say({});
    main_->graphEdited();  // (refreshes this window)
    if (!isVisible()) refresh();
    return true;
}

bool FeatherDesignerWindow::trace() {
    if (selected_ < 0 || selected_ >= static_cast<int>(designs_.size())) return false;
    const FeatherShape shape =
        traceFeatherShape(featherDesignPreview(designs_[static_cast<std::size_t>(selected_)].params, std::nullopt, shaftLength_));
    if (shape.empty()) {
        say(tr("The design's params grow no vane barbs to trace"));
        return false;
    }
    return setShape(shape);
}

bool FeatherDesignerWindow::clearShape() { return setShape(FeatherShape{}); }

bool FeatherDesignerWindow::setMirror(bool mirrored) {
    FeatherShape shape = canvas_->shape();
    if (shape.empty()) return false;
    setFeatherShapeMirrored(shape, mirrored);
    return setShape(shape);
}

bool FeatherDesignerWindow::addDesign(const QString& preset) {
    GroomDocument* doc = main_->document();
    if (!doc) return false;
    // (A plain one: the plain feather preset, fitted to the scalp, named "feather".)
    const std::string from = preset.isEmpty() ? std::string("plain") : preset.toStdString();
    if (node_.isEmpty()) {
        // No feathers yet: Add > Feathers with this design (scattered shafts shaped by the guides,
        // a Grow Feathers node and its Feather Design node, merged with the hair), one undo step.
        if (!main_->addFeathers({QString::fromStdString(from)}, false)) {
            say(tr("Cannot add feathers: %1").arg(main_->lastReport()));
            return false;
        }
        refresh();
        const std::vector<std::string> nodes = doc->featherDesignsNodes();
        if (nodes.empty()) return false;
        pickNode(QString::fromStdString(nodes.back()));
        if (!designs_.empty()) pickDesign(0);
        say(tr("Added feathers: %1").arg(QString::fromStdString(from)));
        return true;
    }
    const std::string path = presetPath("feathers_" + from, presetDirectories());
    std::ifstream in(std::filesystem::u8path(path), std::ios::binary);
    if (path.empty() || !in) {
        say(tr("No feather preset '%1'").arg(QString::fromStdString(from)));
        return false;
    }
    std::stringstream text;
    text << in.rdbuf();
    std::string made;
    const std::string error =
        doc->addFeatherDesign(node_.toStdString(), preset.isEmpty() ? std::string("feather") : from, text.str(), 1.0, &made);
    if (!error.empty()) {
        say(tr("Cannot add the design: %1").arg(QString::fromStdString(error)));
        return false;
    }
    designs_ = doc->featherDesignsIn(node_.toStdString());
    for (std::size_t i = 0; i < designs_.size(); ++i) {
        if (designs_[i].name == made) selected_ = static_cast<int>(i);
    }
    say(tr("Added the design %1").arg(QString::fromStdString(made)));
    main_->graphEdited();
    if (!isVisible()) refresh();
    return true;
}

bool FeatherDesignerWindow::removeDesign() {
    GroomDocument* doc = main_->document();
    if (!doc || selected_ < 0 || selected_ >= static_cast<int>(designs_.size())) return false;
    const std::string error = doc->removeFeatherDesign(node_.toStdString(), designs_[static_cast<std::size_t>(selected_)].name);
    if (!error.empty()) {
        say(tr("Cannot remove the design: %1").arg(QString::fromStdString(error)));
        return false;
    }
    selected_ = std::max(0, selected_ - 1);
    designs_.clear();  // (the pick goes by index, not by the gone name)
    say({});
    main_->graphEdited();
    if (!isVisible()) refresh();
    return true;
}

bool FeatherDesignerWindow::renameDesign(const QString& name) {
    GroomDocument* doc = main_->document();
    if (!doc || selected_ < 0 || selected_ >= static_cast<int>(designs_.size())) return false;
    std::string given;
    const std::string error = doc->renameFeatherDesign(node_.toStdString(), designs_[static_cast<std::size_t>(selected_)].name,
                                                       name.toStdString(), &given);
    if (!error.empty()) {
        say(tr("Cannot rename the design: %1").arg(QString::fromStdString(error)));
        fillDesign();
        return false;
    }
    designs_[static_cast<std::size_t>(selected_)].name = given;  // (refresh keeps the pick by name)
    say({});
    main_->graphEdited();
    if (!isVisible()) refresh();
    return true;
}

bool FeatherDesignerWindow::paintDesign() {
    if (!main_->document() || selected_ < 0 || selected_ >= static_cast<int>(designs_.size())) return false;
    const std::string name = designs_[static_cast<std::size_t>(selected_)].name;  // (a copy: painting refreshes the list)
    // The Grow Feathers node's map<id> for it, a Map node of the map (<design>Map) wired in: seen in
    // the graph, and the node picking by the designs' maps.
    const std::string param = designMapParam(designs_[static_cast<std::size_t>(selected_)].id);
    if (!main_->paintParam(node_, QString::fromStdString(param), QStringLiteral("vertices"), true, QString::fromStdString(name + "Map"))) {
        say(tr("Cannot paint the design %1").arg(QString::fromStdString(name)));
        return false;
    }
    say(tr("Painting where %1 grows: Ctrl paints it away").arg(QString::fromStdString(name)));
    return true;
}

bool FeatherDesignerWindow::setShare(double share) {
    GroomDocument* doc = main_->document();
    if (!doc || selected_ < 0 || selected_ >= static_cast<int>(designs_.size())) return false;
    const std::string error = doc->setFeatherDesignWeight(node_.toStdString(), designs_[static_cast<std::size_t>(selected_)].name, share);
    if (!error.empty()) {
        say(tr("Cannot set the share: %1").arg(QString::fromStdString(error)));
        return false;
    }
    say({});
    main_->graphEdited();
    if (!isVisible()) refresh();
    return true;
}

void FeatherDesignerWindow::fillNotchWidth() {
    const int notch = canvas_->pickedNotch();
    const FeatherShape& shape = canvas_->shape();
    const bool shown = canvas_->tool() == FeatherCanvas::Tool::notch && notch >= 0 && notch < static_cast<int>(shape.notches.size());
    notchWidth_->setVisible(shown);
    notchDepth_->setVisible(shown);
    if (!shown) return;
    const bool was = filling_;
    filling_ = true;
    notchWidth_->setValue(shape.notches[static_cast<std::size_t>(notch)].width);
    notchDepth_->setValue(shape.notches[static_cast<std::size_t>(notch)].depth);
    filling_ = was;
}

// ---- The parts.

namespace {

// A slider's decimals by its control's unit.
int decimalsFor(const FeatherDesignControl& c) {
    if (c.kind == "int") return 0;
    if (c.unit == "length") return 4;
    if (c.unit == "degrees" || c.unit == "angle") return 1;
    return 2;
}

}  // namespace

void FeatherDesignerWindow::buildParts(const std::vector<FeatherDesignControl>& controls) {
    std::map<QString, bool> folded;  // (kept across a rebuild)
    for (CardBlock* b : partBlocks_) {
        folded[b->title()] = b->folded();
        b->hide();
        b->deleteLater();  // (not now: a control's own signal may be running)
    }
    partBlocks_.clear();
    fields_.clear();
    CardBlock* block = nullptr;
    for (const FeatherDesignControl& c : controls) {
        const QString group = QString::fromStdString(c.group);
        if (!block || block->title() != group) {
            block = new CardBlock(group, parts_);
            block->setObjectName(QStringLiteral("featherPart") + group);
            const auto was = folded.find(group);
            // (Open at first: the shaft, the vane and its color; the others a click away.)
            partColumn_->addWidget(block);
            block->setFoldable(was != folded.end() ? was->second : !(group == "Shaft" || group == "Vane" || group == "Color"));
            partBlocks_.push_back(block);
        }
        PartField field{c.name, c.kind, c.choices};
        const QString name = QString::fromStdString(c.name);
        const QString tip = QString::fromStdString(c.description);
        const QString label = QString::fromStdString(c.label);
        auto commit = [this, name](const QString& value) {
            if (!filling_) setPart(name, value);
        };
        if (c.kind == "float" || c.kind == "int") {
            auto* slider = new ValueSlider(block);
            slider->setCaption(label);
            const double lo = c.softMin ? *c.softMin : c.min ? *c.min : 0.0;
            double hi = c.softMax ? *c.softMax : c.max ? *c.max : 1.0;
            if (hi <= lo) hi = lo + 1.0;
            slider->setRange(lo, hi);
            slider->setLimits(c.min ? *c.min : -std::numeric_limits<double>::max(), c.max ? *c.max : std::numeric_limits<double>::max());
            slider->setDecimals(decimalsFor(c));
            slider->setInteger(c.kind == "int");
            slider->setToolTip(tip);
            const std::string control = c.name;
            const bool integer = c.kind == "int";
            auto text = [integer](double v) {
                return integer ? QString::number(std::llround(v)) : QString::number(v, 'g', 17);
            };
            auto dragging = std::make_shared<bool>(false);
            connect(slider, &ValueSlider::pressed, this, [dragging] { *dragging = true; });
            connect(slider, &ValueSlider::released, this, [slider, dragging, commit, text] {
                *dragging = false;
                commit(text(slider->value()));
            });
            connect(slider, &ValueSlider::valueChanged, this, [this, dragging, commit, text, control](double v) {
                if (filling_) return;
                if (*dragging) previewPart(control, text(v).toStdString());
                else commit(text(v));
            });
            field.slider = slider;
            block->rows()->addWidget(slider);
        } else if (c.kind == "bool") {
            auto* check = new QCheckBox(label, block);
            check->setToolTip(tip);
            connect(check, &QCheckBox::toggled, this, [commit](bool on) { commit(on ? QStringLiteral("true") : QStringLiteral("false")); });
            field.check = check;
            block->rows()->addWidget(check);
        } else if (c.kind == "choice") {
            auto* combo = new QComboBox(block);
            for (const std::string& choice : c.choices) combo->addItem(QString::fromStdString(choice));
            combo->setToolTip(tip);
            connect(combo, &QComboBox::activated, this, [commit, combo] {
                commit(QString::fromStdString(nlohmann::json(combo->currentText().toStdString()).dump()));
            });
            field.combo = combo;
            block->rows()->addWidget(fieldRow(block, new QLabel(label), combo));
        } else if (c.kind == "color") {
            auto* color = new ColorEditor(block);
            color->setToolTip(tip);
            const std::string control = c.name;
            connect(color, &ColorEditor::edited, this, [this, color, commit, control](bool live) {
                const std::array<float, 3> rgb = color->linear();
                const std::string value = nlohmann::json::array({rgb[0], rgb[1], rgb[2]}).dump();
                if (live) previewPart(control, value);
                else commit(QString::fromStdString(value));
            });
            field.color = color;
            block->rows()->addWidget(fieldRow(block, new QLabel(label), color));
        } else if (c.kind == "ramp") {
            // A curve root to tip (Angle along, Curl along...): a drag shows its barbs as it goes.
            auto* caption = new QLabel(label, block);
            caption->setToolTip(tip);
            block->rows()->addWidget(caption);
            auto* ramp = new RampEditor(block);
            ramp->setToolTip(tip);
            const std::string control = c.name;
            connect(ramp, &RampEditor::edited, this, [this, ramp, commit, control](bool live) {
                if (filling_) return;
                const std::string value = ramp->value().dump();
                if (live) previewPart(control, value);
                else commit(QString::fromStdString(value));
            });
            field.ramp = ramp;
            block->rows()->addWidget(ramp);
        } else {
            continue;
        }
        partWidget(field)->setObjectName(QStringLiteral("featherPart_") + name);
        fields_.push_back(std::move(field));
    }
}

QWidget* FeatherDesignerWindow::partWidget(const PartField& field) {
    if (field.slider) return field.slider;
    if (field.check) return field.check;
    if (field.combo) return field.combo;
    if (field.ramp) return field.ramp;
    return field.color;
}

void FeatherDesignerWindow::fillParts() {
    const bool any = selected_ >= 0 && selected_ < static_cast<int>(designs_.size());
    std::vector<FeatherDesignControl> controls;
    bool standard = false;
    if (any) {
        const std::string& params = designs_[static_cast<std::size_t>(selected_)].params;
        standard = isStandardFeatherDesign(params);
        if (standard) controls = featherDesignControls(params, shaftLength_);
    }
    parts_->setVisible(standard);
    partsHint_->setVisible(any && !standard);
    if (!standard) return;
    // Built again only when the controls are others (every standard design has the same).
    bool same = controls.size() == fields_.size();
    for (std::size_t i = 0; same && i < controls.size(); ++i) same = controls[i].name == fields_[i].name;
    if (!same) buildParts(controls);
    filling_ = true;
    for (const FeatherDesignControl& c : controls) {
        const auto it = std::find_if(fields_.begin(), fields_.end(), [&](const PartField& f) { return f.name == c.name; });
        if (it == fields_.end()) continue;
        const nlohmann::json v = nlohmann::json::parse(c.value, nullptr, false);
        if (it->slider && c.softMin && c.softMax && *c.softMax > *c.softMin) it->slider->setRange(*c.softMin, *c.softMax);
        if (it->slider && v.is_number()) it->slider->setValue(v.get<double>());
        else if (it->check && v.is_boolean()) it->check->setChecked(v.get<bool>());
        else if (it->combo && v.is_string()) it->combo->setCurrentText(QString::fromStdString(v.get<std::string>()));
        else if (it->color && v.is_array() && v.size() == 3) it->color->setLinear({v[0].get<float>(), v[1].get<float>(), v[2].get<float>()});
        else if (it->ramp) it->ramp->setValue(v);
    }
    filling_ = false;
}

void FeatherDesignerWindow::previewPart(const std::string& control, const std::string& valueJson) {
    if (selected_ < 0 || selected_ >= static_cast<int>(designs_.size())) return;
    try {
        const std::string params = withFeatherDesignValue(designs_[static_cast<std::size_t>(selected_)].params, control, valueJson);
        const FeatherShape& shape = canvas_->shape();
        canvas_->setPreview(featherDesignPreview(params, shape.empty() ? std::nullopt : std::optional<std::string>(featherShapeToJson(shape)),
                                                 shaftLength_));
    } catch (const std::exception&) {
        // (a value it refuses: the release says why)
    }
}

bool FeatherDesignerWindow::setPart(const QString& control, const QString& valueJson) {
    GroomDocument* doc = main_->document();
    if (!doc || selected_ < 0 || selected_ >= static_cast<int>(designs_.size())) return false;
    const std::string error = doc->setFeatherDesignValue(node_.toStdString(), designs_[static_cast<std::size_t>(selected_)].name,
                                                         control.toStdString(), valueJson.toStdString());
    if (!error.empty()) {
        say(tr("Cannot set %1: %2").arg(control, QString::fromStdString(error)));
        fillDesign();  // back to what it is
        return false;
    }
    say({});
    main_->graphEdited();
    if (!isVisible()) refresh();
    return true;
}

bool FeatherDesignerWindow::startFrom(const QString& preset) {
    GroomDocument* doc = main_->document();
    if (!doc || selected_ < 0 || selected_ >= static_cast<int>(designs_.size())) {
        say(tr("Pick a design to start"));
        return false;
    }
    const std::string path = presetPath("feathers_" + preset.toStdString(), presetDirectories());
    std::ifstream in(std::filesystem::u8path(path), std::ios::binary);
    if (path.empty() || !in) {
        say(tr("No feather preset '%1'").arg(preset));
        return false;
    }
    std::stringstream text;
    text << in.rdbuf();
    const std::string error =
        doc->startFeatherDesignFrom(node_.toStdString(), designs_[static_cast<std::size_t>(selected_)].name, preset.toStdString(), text.str());
    if (!error.empty()) {
        say(tr("Cannot start from %1: %2").arg(preset, QString::fromStdString(error)));
        return false;
    }
    say(tr("Started %1 from %2: its parts are yours to change").arg(QString::fromStdString(designs_[static_cast<std::size_t>(selected_)].name), preset));
    main_->graphEdited();
    if (!isVisible()) refresh();
    return true;
}

QWidget* FeatherDesignerWindow::partControl(const QString& control) const {
    for (const PartField& f : fields_) {
        if (f.name == control.toStdString()) return partWidget(f);
    }
    return nullptr;
}

CardBlock* FeatherDesignerWindow::partBlock(const QString& group) const {
    for (CardBlock* b : partBlocks_) {
        if (b->title() == group) return b;
    }
    return nullptr;
}

}  // namespace groomlab::app
