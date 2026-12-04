// SPDX-License-Identifier: Apache-2.0
// MainWindow: the Properties dock's Groom workspace, as Maya's Attribute Editor for the groom
// (engine/ui/properties.json through properties_panel.h: the sections, the labels and tips, the
// order), the controls and what each edits; the groom's HairColor edits shared with the look card;
// and the Photos tab's Look Through (photos_panel.h: the viewport's camera and the photo).

#include "main_window_internal.h"

#include <algorithm>
#include <cmath>

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QPainter>
#include <QPushButton>
#include <QSignalBlocker>
#include <QLineEdit>
#include <QSpinBox>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include "groomlab/hair_color.h"
#include "groomlab/subdivision.h"

#include "glass.h"
#include "groom_tools.h"
#include "guides_panel.h"
#include "param_editors.h"
#include "photos_panel.h"
#include "properties_panel.h"
#include "reference_window.h"
#include "theme.h"
#include "transfer_window.h"
#include "tube_panel.h"
#include "viewport.h"

namespace groomlab::app {

namespace {

QString qs(const std::string& s) { return QString::fromStdString(s); }

// A number field for a row: the row's label goes inside it (PropertiesPanel::setControl, or the
// caption set by the block that holds it), the row's whole width.
ValueSlider* rowSlider(double min, double max, int decimals, double step, const QColor& fill) {
    auto* s = new ValueSlider();
    s->setRange(min, max);
    s->setDecimals(decimals);
    s->setStep(step);
    s->setFill(fill);
    s->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    return s;
}

QCheckBox* check(bool on) {
    auto* c = new QCheckBox();
    c->setChecked(on);
    return c;
}

QSpinBox* spin(int min, int max, int value) {
    auto* s = new QSpinBox();
    s->setRange(min, max);
    s->setValue(value);
    s->setKeyboardTracking(false);
    s->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    return s;
}

QComboBox* combo(const QStringList& items) {
    auto* c = new QComboBox();
    c->addItems(items);
    c->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    c->setMinimumContentsLength(6);
    c->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    return c;
}

QPushButton* smallButton(const QString& text, const QString& tip) {
    auto* b = new QPushButton(text);
    b->setToolTip(tip);
    b->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    return b;
}

// A value as the rows show it, muted (an input's name, a count).
// A one-line value that is cut with an ellipsis where its room ends (never mid-letter), the whole
// text in its tooltip.
class ElidedLabel : public QLabel {
public:
    using QLabel::QLabel;

protected:
    void paintEvent(QPaintEvent* event) override {
        if (wordWrap() || fontMetrics().horizontalAdvance(text()) <= contentsRect().width()) {
            QLabel::paintEvent(event);
            return;
        }
        QPainter painter(this);
        painter.setFont(font());
        painter.setPen(palette().color(foregroundRole()));
        painter.drawText(contentsRect(), Qt::AlignVCenter | Qt::AlignLeft, fontMetrics().elidedText(text(), Qt::ElideRight, contentsRect().width()));
    }
};

QLabel* valueLabel(const QString& text = {}) {
    auto* l = new ElidedLabel(text);
    l->setWordWrap(true);
    l->setTextInteractionFlags(Qt::TextSelectableByMouse);
    l->setStyleSheet(QStringLiteral("color: %1;").arg(theme::textSoft().name()));
    return l;
}

// A ghost icon button for an input's row (the Groom Tools' glyph role): the ui_<icon>.svg tinted
// the dim text, brighter while hovered or pressed.
QToolButton* inputAction(const char* icon, const QString& tip, const QString& name) {
    auto* b = new QToolButton();
    b->setObjectName(name);
    b->setProperty("role", "glyph");
    b->setAutoRaise(true);
    b->setToolTip(tip);
    b->setIconSize(QSize(14, 14));
    const QString resource = QStringLiteral(":/groomlab/icons/ui_%1.svg").arg(QLatin1String(icon));
    QIcon tinted;
    tinted.addPixmap(tintedIcon(resource, theme::textDim(), 14, 2.0), QIcon::Normal);
    tinted.addPixmap(tintedIcon(resource, theme::text(), 14, 2.0), QIcon::Active);
    tinted.addPixmap(tintedIcon(resource, theme::textMuted(), 14, 2.0), QIcon::Disabled);
    b->setIcon(tinted);
    b->setFixedSize(22, 22);
    return b;
}

QWidget* hbox(std::initializer_list<QWidget*> widgets, int stretchFirst = 1) {
    auto* w = new QWidget();
    auto* row = new QHBoxLayout(w);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(6);
    bool first = true;
    for (QWidget* x : widgets) {
        row->addWidget(x, first ? stretchFirst : 0);
        first = false;
    }
    return w;
}

void clearLayout(QLayout* layout) {
    while (QLayoutItem* item = layout->takeAt(0)) {
        if (QWidget* w = item->widget()) w->deleteLater();
        if (QLayout* l = item->layout()) clearLayout(l);
        delete item;
    }
}

// A rotation (camera axes to world: its columns) as a quaternion, and back.
QQuaternion quaternionOf(const CameraMat3& r) {
    const float m[9] = {static_cast<float>(r[0][0]), static_cast<float>(r[0][1]), static_cast<float>(r[0][2]),
                        static_cast<float>(r[1][0]), static_cast<float>(r[1][1]), static_cast<float>(r[1][2]),
                        static_cast<float>(r[2][0]), static_cast<float>(r[2][1]), static_cast<float>(r[2][2])};
    return QQuaternion::fromRotationMatrix(QMatrix3x3(m));
}

CameraMat3 matrixOf(const QQuaternion& q) {
    const QMatrix3x3 m = q.toRotationMatrix();
    CameraMat3 r{};
    for (int i = 0; i < 3; ++i)
        for (int k = 0; k < 3; ++k) r[i][k] = m(i, k);
    return r;
}

}  // namespace

void MainWindow::buildProperties() {
    properties_ = new PropertiesPanel();
    PropertiesPanel* p = properties_;

    // ---- Groom: the preview's density and budget, the strand count, Locked. (properties.json's
    // groomButtons, Maya's two window buttons, are not the app's: its docks are the windows.)
    density_ = rowSlider(0.001, 1.0, 3, 0.01, theme::purple());
    density_->setLimits(0.001, 1.0);
    density_->setValue(1.0);
    p->setControl("density", density_);
    budget_ = rowSlider(0.0, 2000.0, 0, 50.0, theme::purple());
    budget_->setInteger(true);
    budget_->setLimits(0.0, 1000000.0);
    budget_->setValue(kDefaultPointBudget);
    budget_->setFormat([](double v) { return v < 0.5 ? tr("no limit") : QString::number(std::lround(v)) + tr(" k"); });
    p->setControl("budget", budget_);
    strandCount_ = valueLabel(QStringLiteral("0"));
    p->setControl("strandCount", strandCount_);
    locked_ = check(false);
    p->setControl("locked", locked_);
    connect(locked_, &QCheckBox::toggled, this, [this](bool on) { setLocked(on); });
    connect(density_, &ValueSlider::released, this, [this] { reevaluate(); });
    connect(budget_, &ValueSlider::released, this, [this] { reevaluate(); });

    // ---- Inputs: the scalp, its rest pose, the other scalps, the guides, the colliders, the file;
    // a row each (the design's): a muted icon, the name, what it is, and its one action as a
    // ghost icon button (the File row's two: Reload and Save).
    {
        inputsBlock_ = new QWidget();
        // One field-toned list (the style sheet's fieldList): its rows on the fields' value column.
        inputsBlock_->setProperty("role", "fieldList");
        inputsBlock_->setAttribute(Qt::WA_StyledBackground, true);
        auto* grid = new QGridLayout(inputsBlock_);
        grid->setContentsMargins(8, 3, 2, 3);
        grid->setHorizontalSpacing(8);
        grid->setVerticalSpacing(2);
        grid->setColumnStretch(2, 1);
        int row = 0;
        auto add = [&](const char* part, const char* icon, std::initializer_list<QToolButton*> buttons) {
            auto* mark = new QLabel();
            mark->setObjectName(QStringLiteral("inputsIcon_") + QLatin1String(part));
            mark->setPixmap(tintedIcon(QStringLiteral(":/groomlab/icons/ui_%1.svg").arg(QLatin1String(icon)), theme::textMuted(), 14,
                                       inputsBlock_->devicePixelRatioF()));
            mark->setFixedSize(16, 22);
            mark->setAlignment(Qt::AlignCenter);
            auto* label = new QLabel(PropertiesPanel::partLabel("inputs", part));
            label->setProperty("role", "propLabel");
            label->setToolTip(PropertiesPanel::partTip("inputs", part));
            label->setMinimumWidth(80);  // (with the icon: the fields' 104 px label column)
            label->setObjectName(QStringLiteral("inputsLabel_") + QLatin1String(part));
            // One line (the row's height; the whole text in the tip when it is cut).
            auto* value = valueLabel();
            value->setWordWrap(false);
            value->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
            value->setObjectName(QStringLiteral("inputs_") + QLatin1String(part));
            value->setToolTip(label->toolTip());
            auto* actions = new QWidget();
            actions->setObjectName(QStringLiteral("inputsActions_") + QLatin1String(part));
            auto* line = new QHBoxLayout(actions);
            line->setContentsMargins(0, 0, 0, 0);
            line->setSpacing(0);
            for (QToolButton* b : buttons) line->addWidget(b);
            // The value, then this row's own actions (a row with one glyph leaves its value the room).
            auto* tail = new QWidget();
            auto* tailLine = new QHBoxLayout(tail);
            tailLine->setContentsMargins(0, 0, 0, 0);
            tailLine->setSpacing(2);
            tailLine->addWidget(value, 1);
            tailLine->addWidget(actions, 0, Qt::AlignVCenter);
            grid->addWidget(mark, row, 0, Qt::AlignTop);
            grid->addWidget(label, row, 1, Qt::AlignVCenter);
            grid->addWidget(tail, row, 2, 1, 2, Qt::AlignVCenter);
            grid->setRowMinimumHeight(row, 24);
            value->setProperty("row", row);
            ++row;
        };
        auto* transfer = inputAction("link", tr("Transfer to another mesh: the guides, parts and flow re-rooted, the maps projected"),
                                     QStringLiteral("inputs_scalp_transfer"));
        connect(transfer, &QToolButton::clicked, this, [this] { openTransferWindow(); });
        add("scalp", "box", {transfer});
        add("rest", "box", {});
        add("scalps", "box", {});
        auto* edit = inputAction("glyph_rename", tr("Edit the guides in the Groom Tools"), QStringLiteral("inputs_guides_edit"));
        connect(edit, &QToolButton::clicked, this, [this] { showUiPanel(QStringLiteral("guides")); });
        add("guides", "spline", {edit});
        auto* prop = inputAction("plus", tr("Add a collider: a prop mesh beside the groom (an .obj), by its name for ColliderMesh nodes"),
                                 QStringLiteral("inputs_colliders_add"));
        connect(prop, &QToolButton::clicked, this, [this] { chooseProp(); });
        add("colliders", "shield", {prop});
        auto* reload = inputAction("reload", tr("Reload: read the groom file again (another host's edits); unsaved edits are asked about first"),
                                   QStringLiteral("inputs_file_reload"));
        auto* save = inputAction("save", tr("Save: write the groom to its file (Ctrl+S)"), QStringLiteral("inputs_file_save"));
        connect(reload, &QToolButton::clicked, this, [this] { askReload(); });
        connect(save, &QToolButton::clicked, this, [this] { this->save(); });
        add("file", "file", {reload, save});
        p->setBlock("inputs", inputsBlock_);
    }
    // Scalp Subdivision: the scalp's Catmull-Clark levels, and the triangles that makes.
    {
        scalpSubdivision_ = combo({});
        scalpSubdivision_->setObjectName(QStringLiteral("scalpSubdivision"));
        scalpSubdivision_->addItem(tr("Off"), 0);
        for (int level = 1; level <= kMaxSubdivisionLevels; ++level) scalpSubdivision_->addItem(QString::number(level), level);
        scalpTriangles_ = valueLabel();
        scalpTriangles_->setObjectName(QStringLiteral("scalpSubdivisionTriangles"));
        scalpTriangles_->setWordWrap(false);
        // The count gives way first (elided, whole in its tooltip): the row never pushes the dock wider.
        scalpTriangles_->hide();  // shown when the count is a warning (refreshScalpSubdivision)
        scalpSubdivision_->setMinimumWidth(64);
        auto* row = hbox({scalpSubdivision_, scalpTriangles_});
        p->setControl("scalpSubdivision", row);
        scalpSubdivision_->setToolTip(row->toolTip());
        connect(scalpSubdivision_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                [this](int) { setScalpSubdivision(scalpSubdivision_->currentData().toInt()); });
    }
    followScalp_ = check(false);
    p->setControl("followScalp", followScalp_);
    connect(followScalp_, &QCheckBox::toggled, this, [this](bool on) {
        if (document_ && document_->followScalp() != on) setFollowScalp(on);
    });
    // Scaling with the scalp: what the groom's scale follows, its scale now and Set Scale Reference.
    scaleSource_ = combo({});
    scaleSource_->addItem(tr("Surface Area"), static_cast<int>(ScaleSource::Area));
    scaleSource_->addItem(tr("Transform Only"), static_cast<int>(ScaleSource::Transform));
    scaleSource_->addItem(tr("Off"), static_cast<int>(ScaleSource::Off));
    p->setControl("scaleSource", scaleSource_);
    connect(scaleSource_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        if (!document_) return;
        document_->setScaleSource(static_cast<ScaleSource>(scaleSource_->currentData().toInt()));
        refreshDisplayChoices();
        reevaluate();
    });
    {
        groomScale_ = valueLabel(QStringLiteral("1.00x"));
        auto* setReference = smallButton(tr("Set Reference"), QString());
        setReference->setObjectName(QStringLiteral("propSetScaleReference"));
        connect(setReference, &QPushButton::clicked, this, [this] {
            if (!document_) return;
            document_->setScaleReference();
            refreshDisplayChoices();
            reevaluate();
        });
        auto* row = hbox({groomScale_, setReference});
        p->setControl("groomScale", row);
        setReference->setToolTip(row->toolTip());
    }

    // ---- Controls (the Control nodes' sliders): built from the graph as it changes
    // (refreshControlSliders). The hair's color is the HairColor node's (the Graph Editor, the
    // Look card): no rows of its own here (properties.json).
    controlsBlock_ = new QWidget();
    auto* controlsLayout = new QGridLayout(controlsBlock_);
    controlsLayout->setContentsMargins(0, 0, 0, 0);
    p->setBlock("controls", controlsBlock_);
    // The display's own state the Attributes page no longer shows (properties.json: the guides'
    // display is the Groom Tools' guides arrow's, the sculpting display the Correctives', the
    // cards the Cards node's): kept, hidden, as the settings' holders.
    auto* kept = new QWidget(p);
    kept->setObjectName(QStringLiteral("displayKept"));
    kept->hide();
    auto keep = [&](const char* key, QWidget* control) {
        if (p->setControl(key, control)) return;
        control->setParent(kept);
        if (control->objectName().isEmpty()) control->setObjectName(QStringLiteral("prop_") + QLatin1String(key));
    };

    // ---- Display: what shows, the strand colors.
    guides_ = check(settings_.guides);
    keep("guides", guides_);
    flow_ = check(settings_.flow);
    keep("flow", flow_);
    parts_ = check(settings_.parts);
    keep("parts", parts_);
    tubes_ = check(settings_.tubes);
    keep("tubes", tubes_);
    instances_ = check(settings_.instances);
    keep("instances", instances_);
    scalp_ = check(true);
    p->setControl("scalp", scalp_);
    onTop_ = check(true);
    keep("overlaysOnTop", onTop_);
    highlight_ = check(settings_.guideHighlight);
    keep("guideHighlight", highlight_);
    gpuPreview_ = check(gpu_.enabled());
    p->setControl("gpuPreview", gpuPreview_);
    // The strand colors (Maya's strandColorMode): solid or lit under the look, a color set of the
    // scalp at each root, a strand channel over a range, a random color per strand, by clump,
    // by density. The colored modes draw lines (the lookdev ribbons take the material's pigment).
    colorMode_ = combo({});
    for (const auto& [label, mode] : {std::pair<QString, int>{tr("Solid / lit"), kSolidColors}, {tr("Color set"), kColorSetColors},
                                      {tr("Attribute"), kAttributeColors}, {tr("Random"), kRandomColors}, {tr("Clump"), kClumpColors},
                                      {tr("Density"), kDensityColors}}) {
        colorMode_->addItem(label, mode);
    }
    p->setControl("colorMode", colorMode_);
    colorSource_ = combo({});
    colorSource_->setEditable(true);
    p->setControl("colorSource", colorSource_);
    colorMin_ = new QDoubleSpinBox();
    colorMin_->setRange(-1e6, 1e6);
    colorMin_->setDecimals(3);
    colorMin_->setKeyboardTracking(false);
    colorMin_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);  // not the width of "-1000000.000"
    p->setControl("colorMin", colorMin_);
    colorMax_ = new QDoubleSpinBox();
    colorMax_->setRange(-1e6, 1e6);
    colorMax_->setDecimals(3);
    colorMax_->setValue(1.0);
    colorMax_->setKeyboardTracking(false);
    colorMax_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    {
        // Auto Range: Min and Max at the lowest and highest value of the source on the strands shown.
        auto* autoRange = smallButton(tr("Auto Range"), tr("Min and Max set to the lowest and highest value of the source on the "
                                                          "strands shown"));
        autoRange->setObjectName(QStringLiteral("propColorAutoRange"));
        connect(autoRange, &QPushButton::clicked, this, [this] { autoColorRange(); });
        p->setControl("colorMax", hbox({colorMax_, autoRange}));
    }
    // A painted map drawn on the scalp (the Maya plugin's show_map_on_scalp).
    scalpMap_ = combo({});
    p->setControl("scalpMap", scalpMap_);
    scalpMapChannel_ = combo({QStringLiteral("rgb"), QStringLiteral("r"), QStringLiteral("g"), QStringLiteral("b"), QStringLiteral("a")});
    p->setControl("scalpMapChannel", scalpMapChannel_);

    // ---- The guides' display (the Groom Tools' guides arrow: guideDisplayPopup).
    guideWidth_ = rowSlider(1.0, 12.0, 1, 0.5, theme::emerald());
    guideWidth_->setLimits(1.0, 16.0);
    guideWidth_->setValue(settings_.guideWidth);
    keep("guideWidth", guideWidth_);
    guidePoints_ = combo({tr("Off"), tr("Roots and tips"), tr("All")});
    guidePoints_->setCurrentIndex(settings_.guidePoints);
    keep("guidePoints", guidePoints_);
    guideSmoothing_ = spin(1, 16, settings_.guideSmoothing);
    keep("guideSmoothing", guideSmoothing_);
    isolateGroup_ = new QLineEdit(QString::fromStdString(settings_.isolateGroup));
    isolateGroup_->setPlaceholderText(tr("None"));
    keep("isolateGroup", isolateGroup_);
    guideColorMode_ = combo({tr("Group"), tr("Painted Layer")});
    guideColorMode_->setCurrentIndex(settings_.guideColorMode == 1 ? 1 : 0);
    keep("guideColorMode", guideColorMode_);
    guideColorLayer_ = combo({});  // the guide layers (refreshDisplayChoices)
    keep("guideColorLayer", guideColorLayer_);

    // ---- Display > Strand Shading.
    lighting_ = check(settings_.lighting);
    p->setControl("lighting", lighting_);
    lookdev_ = check(true);
    p->setControl("lookdev", lookdev_);
    widthCoverage_ = check(settings_.widthCoverage);
    p->setControl("widthCoverage", widthCoverage_);
    coverageDensity_ = check(settings_.coverageDensity);
    p->setControl("coverageDensity", coverageDensity_);
    clumpLod_ = check(settings_.clumpLod);
    p->setControl("clumpLod", clumpLod_);
    auto* lodError = rowSlider(0.01, 0.45, 3, 0.01, theme::blue());
    lodError->setLimits(0.01, 0.45);
    lodError->setValue(settings_.clumpLodError);
    p->setControl("clumpLodError", lodError);
    auto* ribbonWidth = rowSlider(0.0, 10.0, 2, 0.05, theme::blue());
    ribbonWidth->setLimits(0.0, 1000.0);
    ribbonWidth->setValue(settings_.ribbonWidthScale);
    p->setControl("ribbonWidthScale", ribbonWidth);

    // ---- While sculpting: the strands while a stroke is live, the density they evaluate at (the
    // Correctives' Display while sculpting).
    sculptDisplay_ = combo({});
    for (const ui::json& c : ui::Definitions::shipped().choices("sculptDisplay")) {
        sculptDisplay_->addItem(qs(c.value("label", std::string())));
        sculptDisplay_->setItemData(sculptDisplay_->count() - 1, qs(c.value("tip", std::string())), Qt::ToolTipRole);
    }
    sculptDisplay_->setCurrentIndex(std::clamp(settings_.sculptDisplay, 0, std::max(0, sculptDisplay_->count() - 1)));
    keep("sculptDisplay", sculptDisplay_);
    sculptDensity_ = rowSlider(0.01, 1.0, 2, 0.05, theme::emerald());
    sculptDensity_->setLimits(0.01, 1.0);
    sculptDensity_->setValue(brush_.sculptDensity);
    keep("sculptDensity", sculptDensity_);
    sculptSegments_ = rowSlider(0.0, 64.0, 0, 1.0, theme::emerald());
    sculptSegments_->setLimits(0.0, 1024.0);
    sculptSegments_->setValue(brush_.sculptSegments);
    keep("sculptSegments", sculptSegments_);

    // ---- The cards (the Cards node's; Cards mode shows them).
    cardsView_ = check(false);
    cardsView_->setEnabled(false);
    keep("cardsView", cardsView_);
    cardDensitySlider_ = rowSlider(0.01, 1.0, 2, 0.05, theme::yellow());
    cardDensitySlider_->setLimits(0.01, 1.0);
    cardDensitySlider_->setValue(cardDensity_);
    keep("cardDensity", cardDensitySlider_);

    // ---- Rendering > Render Overrides and Level of Detail (the V-Ray and RenderMan renders, the exports).
    auto overrideSlider = [&](const char* key, float RenderOverrides::* member, double max, double limit) {
        auto* s = rowSlider(0.0, max, 3, 0.05, theme::red());
        s->setLimits(0.0, limit);
        s->setValue(renderOverrides_.*member);
        p->setControl(key, s);
        connect(s, &ValueSlider::valueChanged, this, [this, member](double v) {
            renderOverrides_.*member = static_cast<float>(v);
            if (document_) document_->setRenderOverrides(renderOverrides_);  // its exports and renders
        });
    };
    overrideSlider("renderDensity", &RenderOverrides::density, 1.0, 1.0);
    overrideSlider("renderWidthScale", &RenderOverrides::widthScale, 4.0, 1000.0);
    overrideSlider("renderLengthScale", &RenderOverrides::lengthScale, 4.0, 1000.0);
    auto lodCheck = [&](const char* key, bool LodSettings::* member) {
        QCheckBox* c = check(renderLod_.*member);
        p->setControl(key, c);
        connect(c, &QCheckBox::toggled, this, [this, member](bool on) { renderLod_.*member = on; });
    };
    auto lodSlider = [&](const char* key, float LodSettings::* member, double max, int decimals) {
        auto* s = rowSlider(0.0, max, decimals, max / 100.0, theme::red());
        s->setLimits(0.0, 1e9);
        s->setValue(renderLod_.*member);
        p->setControl(key, s);
        connect(s, &ValueSlider::valueChanged, this, [this, member](double v) { renderLod_.*member = static_cast<float>(v); });
    };
    lodCheck("lodDistance", &LodSettings::distance);
    lodSlider("lodNear", &LodSettings::nearDistance, 100.0, 2);
    lodSlider("lodFar", &LodSettings::farDistance, 1000.0, 1);
    lodSlider("lodMinDensity", &LodSettings::minDensity, 1.0, 3);
    lodSlider("lodWidthCompensation", &LodSettings::widthCompensation, 1.0, 3);
    lodCheck("cameraCull", &LodSettings::frustum);
    lodSlider("cullMargin", &LodSettings::margin, 1.0, 3);
    lodCheck("backfaceCull", &LodSettings::backface);
    lodSlider("backfaceAngle", &LodSettings::backfaceAngle, 90.0, 1);
    // A switch's settings follow it: off, they are dimmed (they do nothing until it is on).
    auto follows = [p](const char* driver, std::initializer_list<const char*> keys) {
        auto* c = qobject_cast<QCheckBox*>(p->control(driver));
        if (!c) return;
        std::vector<std::string> deps(keys.begin(), keys.end());
        auto apply = [p, deps](bool on) {
            for (const std::string& k : deps) {
                if (QWidget* w = p->control(k)) w->setEnabled(on);
                if (QLabel* l = p->label(k)) l->setEnabled(on);
            }
        };
        connect(c, &QCheckBox::toggled, p, apply);
        apply(c->isChecked());
    };
    follows("lodDistance", {"lodNear", "lodFar", "lodMinDensity", "lodWidthCompensation"});
    follows("cameraCull", {"cullMargin"});
    follows("backfaceCull", {"backfaceAngle"});

    p->finish();
    shell_->setPanelContent(AppShell::Panel::Display, tr("Properties"), theme::purple(), p);
    fillGuideDisplay();

    // ---- What the display controls edit.
    auto toggle = [this](QCheckBox* box, bool DisplaySettings::* member, bool coverage = false) {
        connect(box, &QCheckBox::toggled, this, [this, member, coverage](bool on) {
            settings_.*member = on;
            redisplay();
            if (coverage) viewport_->update();
        });
    };
    toggle(guides_, &DisplaySettings::guides);
    connect(guides_, &QCheckBox::toggled, groomTools_, &GroomTools::setGuidesVisible);  // the guides' eye follows
    toggle(flow_, &DisplaySettings::flow);
    toggle(parts_, &DisplaySettings::parts);
    toggle(highlight_, &DisplaySettings::guideHighlight);
    toggle(tubes_, &DisplaySettings::tubes);
    toggle(instances_, &DisplaySettings::instances);
    toggle(lighting_, &DisplaySettings::lighting);
    toggle(widthCoverage_, &DisplaySettings::widthCoverage, true);
    toggle(coverageDensity_, &DisplaySettings::coverageDensity, true);
    toggle(clumpLod_, &DisplaySettings::clumpLod, true);
    connect(lookdev_, &QCheckBox::toggled, this, [this](bool on) { setLookdev(on); });
    connect(gpuPreview_, &QCheckBox::toggled, this, [this](bool on) { setGpuPreview(on); });
    connect(onTop_, &QCheckBox::toggled, this, [this](bool on) {
        viewport_->renderer().setOverlaysOnTop(on);
        viewport_->update();
    });
    connect(scalp_, &QCheckBox::toggled, this, [this](bool on) {
        viewport_->renderer().setShowScalp(on);
        viewport_->renderer().invalidateAccumulation();
        viewport_->update();
    });
    connect(colorMode_, &QComboBox::currentIndexChanged, this, [this](int) { applyDisplayOptions(); });
    connect(colorSource_, &QComboBox::currentTextChanged, this, [this](const QString&) { applyDisplayOptions(); });
    connect(colorMin_, &QDoubleSpinBox::valueChanged, this, [this](double) { applyDisplayOptions(); });
    connect(colorMax_, &QDoubleSpinBox::valueChanged, this, [this](double) { applyDisplayOptions(); });
    connect(guidePoints_, &QComboBox::currentIndexChanged, this, [this](int) { applyDisplayOptions(); });
    connect(guideWidth_, &ValueSlider::valueChanged, this, [this](double) { applyDisplayOptions(); });
    connect(scalpMap_, &QComboBox::currentIndexChanged, this, [this](int) { applyDisplayOptions(); });
    connect(scalpMapChannel_, &QComboBox::currentIndexChanged, this, [this](int) { applyDisplayOptions(); });
    connect(cardsView_, &QCheckBox::toggled, this, [this](bool) { applyDisplayOptions(); });
    auto number = [this](QSpinBox* box, int DisplaySettings::* member) {
        connect(box, &QSpinBox::valueChanged, this, [this, member](int v) {
            settings_.*member = v;
            redisplay();
        });
    };
    number(guideSmoothing_, &DisplaySettings::guideSmoothing);
    connect(isolateGroup_, &QLineEdit::editingFinished, this, [this] {
        settings_.isolateGroup = isolateGroup_->text().trimmed().toStdString();
        redisplay();
    });
    connect(guideColorMode_, &QComboBox::currentIndexChanged, this, [this](int mode) {
        settings_.guideColorMode = mode;
        properties_->setRowVisible("guideColorLayer", mode == 1);
        guideColorLayer_->setVisible(mode == 1);
        redisplay();
    });
    connect(guideColorLayer_, &QComboBox::currentIndexChanged, this, [this](int) {
        settings_.guideColorLayer = guideColorLayer_->currentData().toString().toStdString();
        redisplay();
    });
    connect(lodError, &ValueSlider::valueChanged, this, [this](double v) {
        settings_.clumpLodError = static_cast<float>(v);
        redisplay();
        viewport_->update();
    });
    connect(ribbonWidth, &ValueSlider::valueChanged, this, [this](double v) {
        settings_.ribbonWidthScale = static_cast<float>(v);
        redisplay();
        viewport_->update();
    });
    connect(sculptDisplay_, &QComboBox::currentIndexChanged, this, [this](int v) {
        settings_.sculptDisplay = v;
        redisplay();
    });
    connect(sculptDensity_, &ValueSlider::valueChanged, this, [this](double v) { brush_.sculptDensity = static_cast<float>(v); });
    connect(sculptSegments_, &ValueSlider::valueChanged, this, [this](double v) { brush_.sculptSegments = static_cast<int>(std::lround(v)); });
    connect(cardDensitySlider_, &ValueSlider::valueChanged, this, [this](double v) { cardDensity_ = static_cast<float>(v); });
    connect(cardDensitySlider_, &ValueSlider::released, this, [this] {
        if (document_ && settings_.cardsView) reevaluate();
    });

    // ---- The Photos tab (photos_panel.h): the viewport looks through a photo's camera.
    photos_ = new PhotosPanel();
    groomTools_->setPhotosContent(photos_);
    connect(photos_, &PhotosPanel::lookThroughRequested, this, [this](int index, bool on) { lookThroughPhoto(index, on); });
    connect(photos_, &PhotosPanel::displayChanged, this, [this] { refreshPhotoBackdrop(); });
    connect(photos_, &PhotosPanel::message, this, [this](const QString& text) { report(text); });
    connect(photos_, &PhotosPanel::edited, this, [this] {
        refreshTitle();
        if (referenceWindow_) referenceWindow_->photosChanged();
    });
    connect(photos_, &PhotosPanel::alignRequested, this, [this](int index) { openPhotoAlign(index); });
    installOutliner();  // ---- The Outliner tab (outliner_panel.h): the document's grooms
    // Morph to Photos / Reset Morph: the groom onto the reshaped scalp, by its UVs (else the closest
    // point: the shapes lie close), its maps carried with it.
    connect(photos_, &PhotosPanel::morphRequested, this, [this](std::shared_ptr<const ScalpMesh> scalp, const QString& what) {
        if (refuseWhileBusy(tr("morphing the scalp"))) return;
        settleCommit();
        TransferOptions options;
        options.method = scalp->hasUVs() ? TransferMethod::UV : TransferMethod::Closest;
        transferOnto(scalp, options, true, what);
    });
    lookStore_ = new QTimer(this);
    lookStore_->setSingleShot(true);
    lookStore_->setInterval(250);
    connect(lookStore_, &QTimer::timeout, this, [this] { storeLookThroughCamera(); });
    connect(viewport_, &Viewport::cameraChanged, this, [this] {
        if (!lookPhoto_.isEmpty() && viewport_->camera().lookingThrough() && !viewport_->camera().lookThroughLocked()) lookStore_->start();
    });
}

bool MainWindow::morphScalpToPhotos(double stiffness, bool symmetric, bool reset, QString* error) {
    if (!document_ || !photos_) {
        if (error) *error = tr("No groom open");
        return false;
    }
    if (refuseWhileBusy(tr("morphing the scalp"))) {
        if (error) *error = tr("the app is busy (an export, a bake or a simulation): try again when it is done");
        return false;
    }
    std::shared_ptr<const ScalpMesh> scalp;
    if (reset) {
        scalp = photos_->unmorphedScalp();
        if (!scalp) {
            if (error) *error = tr("the scalp is not morphed (morph_to_photos first)");
            return false;
        }
    } else {
        scalp = photos_->morphedScalp(stiffness, symmetric, error);
        if (!scalp) return false;
    }
    settleCommit();
    TransferOptions options;
    options.method = scalp->hasUVs() ? TransferMethod::UV : TransferMethod::Closest;
    if (!transferOnto(scalp, options, true, reset ? tr("its unmorphed scalp") : tr("the photos"))) {
        if (error && error->isEmpty()) *error = tr("the groom could not be carried onto the morphed scalp");
        return false;
    }
    return true;
}

void MainWindow::refreshProperties() {
    if (!properties_) return;
    const bool open = document_ != nullptr;
    properties_->setEnabled(true);
    // The inputs.
    // An input it has: the soft text; none (yet): italic and muted, as the design's.
    auto set = [this](const char* part, const QString& text) {
        auto* l = inputsBlock_->findChild<QLabel*>(QStringLiteral("inputs_") + QLatin1String(part));
        if (!l) return;
        l->setText(text);
        l->setToolTip(text);
        const bool none = text == tr("none") || text.startsWith(tr("none yet")) || text == QStringLiteral("—");
        const QString key = QLatin1String(part);
        if (key == QStringLiteral("rest") || key == QStringLiteral("scalps")) {
            const bool shown = !none;
            for (const QString& name : {QStringLiteral("inputsIcon_"), QStringLiteral("inputsLabel_"), QStringLiteral("inputs_"), QStringLiteral("inputsActions_")}) {
                if (auto* w = inputsBlock_->findChild<QWidget*>(name + key)) w->setVisible(shown);
            }
            if (auto* grid = qobject_cast<QGridLayout*>(inputsBlock_->layout())) grid->setRowMinimumHeight(l->property("row").toInt(), shown ? 24 : 0);
        }
        l->setStyleSheet(none ? QStringLiteral("color: %1; font-style: italic;").arg(theme::textMuted().name())
                              : QStringLiteral("color: %1;").arg(theme::textSoft().name()));
    };
    if (open) {
        const GroomFile& file = document_->file();
        const MeshPtr& scalp = file.data.scalp;
        set("scalp", scalp ? tr("%n vertices", "", static_cast<int>(scalp->pointCount())) : tr("none"));
        set("rest", scalp && scalp->hasRest() ? tr("the scalp's rest pose") : tr("none"));
        QStringList scalps;
        for (const auto& [name, mesh] : file.data.scalps) scalps << qs(name);
        set("scalps", scalps.isEmpty() ? tr("none") : scalps.join(QStringLiteral(", ")));
        std::size_t guides = 0, groups = 0;
        if (const HierarchyPtr h = document_->session().authoredHierarchy()) {
            guides = h->guides().size();
            groups = h->groups().size();
        }
        // None of its own: the guides the graph makes or the file holds (as the stats line says
        // them), else none yet.
        const ViewResult& view = document_->lastView();
        const std::size_t made = view.hierarchy ? view.hierarchy->guides().size() : file.data.guides ? file.data.guides->guides().size() : 0;
        set("guides", guides  ? tr("%1 guides · %2 group%3").arg(guides).arg(groups).arg(groups == 1 ? QString() : QStringLiteral("s"))
                      : made  ? tr("%1 from %2").arg(made).arg(view.hierarchy ? tr("the graph") : tr("the file"))
                              : tr("none yet: place them"));
        QStringList colliders;
        for (const auto& [name, mesh] : file.data.meshes) colliders << qs(name);
        for (const SurfacePtr& prop : props_) {
            if (prop->mesh && !prop->isEye && !colliders.contains(qs(prop->name))) colliders << qs(prop->name);
        }
        set("colliders", colliders.isEmpty() ? tr("none") : colliders.join(QStringLiteral(", ")));
        set("file", document_->path().empty() ? tr("(not saved yet)") : QFileInfo(qs(document_->path())).fileName());
        if (auto* l = inputsBlock_->findChild<QLabel*>(QStringLiteral("inputs_file"))) l->setToolTip(qs(document_->path()));
        const QSignalBlocker block(followScalp_);
        followScalp_->setChecked(document_->followScalp());
        followScalp_->setEnabled((scalp && scalp->hasRest()) || document_->followScalp());
    } else {
        for (const char* part : {"scalp", "rest", "scalps", "guides", "colliders", "file"}) set(part, QStringLiteral("—"));
    }
    for (QWidget* w : {static_cast<QWidget*>(inputsBlock_), static_cast<QWidget*>(followScalp_), static_cast<QWidget*>(scaleSource_),
                       static_cast<QWidget*>(locked_)}) {
        w->setEnabled(open && (w != followScalp_ || followScalp_->isEnabled()));
    }
    refreshScalpSubdivision();
    // The display's own state as other panels change it (Isolate, While sculpting).
    {
        const QSignalBlocker a(isolateGroup_), b(guideColorMode_), c(sculptDisplay_), d(guideColorLayer_);
        isolateGroup_->setText(QString::fromStdString(settings_.isolateGroup));
        guideColorMode_->setCurrentIndex(settings_.guideColorMode == 1 ? 1 : 0);
        guideColorLayer_->setCurrentIndex(std::max(0, guideColorLayer_->findData(QString::fromStdString(settings_.guideColorLayer))));
        sculptDisplay_->setCurrentIndex(std::clamp(settings_.sculptDisplay, 0, std::max(0, sculptDisplay_->count() - 1)));
        if (!sculptDensity_->editing()) sculptDensity_->setValue(brush_.sculptDensity);
        if (!sculptSegments_->editing()) sculptSegments_->setValue(brush_.sculptSegments);
    }
    // Source applies to the modes that read one (a color set, a channel).
    const int mode = colorMode_->currentData().toInt();
    properties_->setRowVisible("colorSource", mode == kColorSetColors || mode == kAttributeColors || mode == kClumpColors);
    properties_->setRowVisible("colorMin", mode == kAttributeColors);
    properties_->setRowVisible("colorMax", mode == kAttributeColors);
    properties_->setRowVisible("guideColorLayer", settings_.guideColorMode == 1);
    guideColorLayer_->setVisible(settings_.guideColorMode == 1);
    refreshControlSliders();
}

void MainWindow::fillGuideDisplay() {
    // The Groom Tools' guides arrow (the Simple layout, Maya's guides display): one row of what
    // shows (Guides, Parts, Flow, Instances), then how the guides draw (Width, Points and Colors as
    // segments, Smoothed). The pills and segments mirror the display's own controls (they carry the
    // settings; hidden off the Attributes page). The tubes have an eye and an arrow of their own in
    // the Groom Tools' header (the eye mirrors the display's Tubes; the arrow: the tubes' look).
    QVBoxLayout* rows = groomTools_->guideDisplayRows();
    QWidget* host = rows->parentWidget();
    auto mirror = [&](FlowLayout* flow, const QString& label, const char* name, QCheckBox* box, const QString& tip) {
        QToolButton* c = makePill(label, tip, host);
        c->setObjectName(QLatin1String(name));
        c->setChecked(box->isChecked());
        connect(c, &QToolButton::toggled, box, [box](bool on) {
            if (box->isChecked() != on) box->setChecked(on);
        });
        connect(box, &QCheckBox::toggled, c, [c](bool on) {
            const QSignalBlocker block(c);
            c->setChecked(on);
        });
        flow->addWidget(c);
        return c;
    };
    FlowLayout* shown = nullptr;
    QWidget* chips = pillRow(host, &shown);
    chips->setObjectName(QStringLiteral("guideDisplayChips"));
    mirror(shown, tr("Guides"), "display_guides", guides_, tr("The guides (with their part lines and flow; the eye beside the arrow)"));
    mirror(shown, tr("Parts"), "display_parts", parts_, tr("The part lines the Part tool draws"));
    mirror(shown, tr("Flow"), "display_flow", flow_, tr("The flow arrows and the field they make (a pale preview)"));
    groomTools_->setTubesVisible(tubes_->isChecked());
    // The brushes' hover outline: the guides shown and their Highlight on.
    auto highlights = [this] { brush_.setHighlightsGuides(guides_->isChecked() && highlight_->isChecked()); };
    highlights();
    connect(guides_, &QCheckBox::toggled, this, highlights);
    connect(highlight_, &QCheckBox::toggled, this, highlights);
    connect(groomTools_, &GroomTools::tubesVisibilityToggled, tubes_, [this](bool on) {
        if (tubes_->isChecked() != on) tubes_->setChecked(on);
    });
    connect(tubes_, &QCheckBox::toggled, groomTools_, [this](bool on) { groomTools_->setTubesVisible(on); });
    mirror(shown, tr("Instances"), "display_instances", instances_, tr("Each Instance node's copies of its prototype mesh (else small markers)"));
    rows->addWidget(chips);

    // ---- Guides: how they draw.
    auto* title = new QLabel(tr("Guides"), host);
    title->setProperty("role", "listTitle");
    rows->addWidget(title);
    guideWidth_->setCaption(tr("Width"));
    guideWidth_->setParent(host);
    guideWidth_->setToolTip(tr("The guides' width in pixels (selected guides one more)"));
    rows->addWidget(guideWidth_);
    auto field = [&](const QString& label, QWidget* control, const QString& tip) {
        auto* name = new QLabel(label, host);
        name->setProperty("role", "propLabel");
        name->setToolTip(tip);
        control->setToolTip(tip);
        QFrame* row = fieldRow(host, name, control);
        rows->addWidget(row);
        return row;
    };
    // Points and Colors: a few choices each, as a track of segments (each mirrors its combo's index).
    auto segments = [&](const QString& label, const char* name, QComboBox* box, const std::vector<std::pair<QString, QString>>& items,
                        const QString& tip) {
        FlowLayout* track = nullptr;
        QWidget* row = segmentRow(host, &track);
        auto* group = new QButtonGroup(row);
        group->setExclusive(true);
        for (std::size_t i = 0; i < items.size(); ++i) {
            QToolButton* c = makeChip(items[i].first, items[i].second, row);
            c->setObjectName(QStringLiteral("%1_%2").arg(QLatin1String(name)).arg(i));
            c->setChecked(box->currentIndex() == static_cast<int>(i));
            group->addButton(c, static_cast<int>(i));
            track->addWidget(c);
        }
        connect(group, &QButtonGroup::idClicked, box, [box](int id) {
            if (box->currentIndex() != id) box->setCurrentIndex(id);
        });
        connect(box, &QComboBox::currentIndexChanged, group, [group](int index) {
            if (QAbstractButton* b = group->button(index)) {
                const QSignalBlocker block(group);
                b->setChecked(true);
            }
        });
        return field(label, row, tip);
    };
    segments(tr("Points"), "display_guidePoints", guidePoints_,
             {{tr("Off"), tr("No dots")}, {tr("Ends"), tr("A dot at each guide's root and tip")}, {tr("All"), tr("A dot at every point")}},
             tr("The guides' points as dots: off, roots and tips, or all"));
    segments(tr("Colors"), "display_guideColorMode", guideColorMode_,
             {{tr("Group"), tr("Each guide group's own color")}, {tr("Layer"), tr("A painted guide layer's values, black to white")}},
             tr("Each guide group's own color, or a painted guide layer from black to white"));
    QWidget* layer = field(tr("Layer"), guideColorLayer_, tr("The painted guide layer Colors shows (Layer), black 0 to white 1"));
    layer->setObjectName(QStringLiteral("guideColorLayerRow"));
    guideColorLayer_->setVisible(settings_.guideColorMode == 1);
    connect(guideColorMode_, &QComboBox::currentIndexChanged, layer, [layer](int mode) { layer->setVisible(mode == 1); });
    layer->setVisible(settings_.guideColorMode == 1);
    // Smoothed: the guides drawn as a smooth curve through their points (Guide Smoothing's pieces
    // per segment, 4 when turned on), else straight segments (1).
    FlowLayout* look = nullptr;
    QWidget* lookRow = pillRow(host, &look);
    lookRow->setObjectName(QStringLiteral("guideLookChips"));
    QToolButton* smoothed = makePill(tr("Smoothed"), tr("Guides draw as a smooth curve through their points (off: straight segments)"), host);
    smoothed->setObjectName(QStringLiteral("display_guideSmoothing"));
    smoothed->setChecked(guideSmoothing_->value() > 1);
    connect(smoothed, &QToolButton::toggled, guideSmoothing_, [this](bool on) {
        if ((guideSmoothing_->value() > 1) != on) guideSmoothing_->setValue(on ? std::max(4, smoothKept_) : 1);
    });
    connect(guideSmoothing_, &QSpinBox::valueChanged, smoothed, [this, smoothed](int v) {
        if (v > 1) smoothKept_ = v;
        const QSignalBlocker block(smoothed);
        smoothed->setChecked(v > 1);
    });
    look->addWidget(smoothed);
    mirror(look, tr("On top"), "display_overlaysOnTop", onTop_,
           tr("Guides, parts and flow draw over the hair (off: hidden behind the hair and the head)"));
    mirror(look, tr("Highlight"), "display_guideHighlight", highlight_,
           tr("Before you press, the guides a brush would touch are outlined under the cursor (none while the guides are hidden)"));
    rows->addWidget(lookRow);
}

bool MainWindow::autoColorRange() {
    float lo = 0.0f, hi = 0.0f;
    const StrandsPtr strands = document_ ? document_->lastView().strands : nullptr;
    if (!strands || !strandChannelRange(*strands, colorSource_->currentText().trimmed().toStdString(), lo, hi)) {
        report(tr("The strands shown have no channel %1").arg(colorSource_->currentText().trimmed()));
        return false;
    }
    {
        const QSignalBlocker a(colorMin_), b(colorMax_);
        colorMin_->setValue(lo);
        colorMax_->setValue(hi);
    }
    applyDisplayOptions();
    return true;
}

namespace {

// Past this many triangles the refined scalp slows the brushes, the picks and the viewport.
constexpr std::size_t kLargeScalpTriangles = 2000000;

QString triangleCountText(std::size_t n) {
    if (n >= 1000000) return QString::number(static_cast<double>(n) / 1e6, 'f', 1) + QStringLiteral("M");
    if (n >= 10000) return QString::number(std::lround(static_cast<double>(n) / 1e3)) + QStringLiteral("k");
    return QString::number(n);
}

}  // namespace

void MainWindow::setScalpSubdivision(int levels) {
    if (!document_ || document_->scalpSubdivision() == levels) return;
    if (refuseWhileBusy(tr("changing Scalp Subdivision"))) {
        refreshScalpSubdivision();
        return;
    }
    const std::string error = document_->setScalpSubdivision(levels);
    if (!error.empty()) {
        report(QString::fromStdString(error));
        refreshScalpSubdivision();
        return;
    }
    const MeshPtr& scalp = document_->file().data.scalp;
    const std::size_t triangles = scalp ? GroomDocument::refinedTriangleCount(*scalp, document_->scalpLevels()) : 0;
    if (triangles > kLargeScalpTriangles) {
        report(tr("Scalp Subdivision %1: the scalp has %2 triangles now; brushes, picks and the viewport slow down (a lower level, "
                  "or a lighter scalp, keeps them quick)")
                   .arg(levels)
                   .arg(triangleCountText(triangles)),
               false);
    }
    refreshUndoActions();
    reevaluate();
    refreshScalpSubdivision();
}

void MainWindow::refreshScalpSubdivision() {
    if (!scalpSubdivision_) return;
    const MeshPtr scalp = document_ ? document_->file().data.scalp : nullptr;
    {
        const QSignalBlocker block(scalpSubdivision_);
        scalpSubdivision_->setCurrentIndex(std::max(0, scalpSubdivision_->findData(document_ ? document_->scalpSubdivision() : 0)));
    }
    scalpSubdivision_->setEnabled(scalp != nullptr);
    // The Transfer and Guides from Photos windows show (and pick on) the scalp at its level.
    if (transferWindow_) transferWindow_->refreshScalp();
    if (referenceWindow_) referenceWindow_->refreshScalp();
    if (!scalp) {
        scalpTriangles_->clear();
        scalpTriangles_->setToolTip(QString());
        return;
    }
    // The triangles the hair grows on: the scalp refined by the levels the groom uses (a Scalp node
    // may ask for other than this setting).
    const int levels = document_->scalpLevels();
    const std::size_t triangles = GroomDocument::refinedTriangleCount(*scalp, levels);
    QString text = tr("%1 triangles").arg(triangleCountText(triangles));
    QString tip = tr("The scalp the hair grows on: %1 triangles (the mesh itself: %2)")
                      .arg(QLocale().toString(static_cast<qulonglong>(triangles)))
                      .arg(QLocale().toString(static_cast<qulonglong>(scalp->triangleCount())));
    if (levels != document_->scalpSubdivision()) {
        text += tr(" (Scalp node: %1)").arg(levels == 0 ? tr("off") : QString::number(levels));
        tip += tr(". A Scalp node in the graph refines it by %1, not Match Render").arg(levels);
    }
    if (triangles > kLargeScalpTriangles) {
        tip += tr(". That many triangles slow the brushes, the picks and the viewport");
    }
    scalpTriangles_->setText(text);
    scalpTriangles_->setToolTip(tip);
    // The combo says it too (the count beside it shows only when it is a warning: too many).
    scalpSubdivision_->setToolTip(text + QStringLiteral(": ") + tip);
    scalpTriangles_->setVisible(triangles > kLargeScalpTriangles);
    scalpTriangles_->setStyleSheet(QStringLiteral("color: %1;").arg(
        (triangles > kLargeScalpTriangles ? theme::warningText() : theme::textSoft()).name()));
}

void MainWindow::refreshControlSliders() {
    std::vector<GroomDocument::ControlSlider> sliders;
    if (document_) sliders = document_->controlSliders();
    std::string key;
    for (const auto& c : sliders) key += c.node + "|" + c.name + "|" + std::to_string(c.min) + "|" + std::to_string(c.max) + ";";
    if (key == controlsKey_ && controlsBlock_->layout()->count() > 0) {
        // The same sliders: their values (a reload, an undo) unless one is held.
        for (const auto& c : sliders) {
            auto* s = controlsBlock_->findChild<ValueSlider*>(QStringLiteral("control_") + qs(c.name));
            if (s && !s->editing() && std::abs(s->value() - c.value) > 1e-9) s->setValue(c.value);
        }
        return;
    }
    controlsKey_ = key;
    auto* grid = static_cast<QGridLayout*>(controlsBlock_->layout());
    clearLayout(grid);
    grid->setHorizontalSpacing(10);
    grid->setVerticalSpacing(5);
    grid->setColumnStretch(0, 2);
    grid->setColumnStretch(1, 3);
    // A folded Controls card with none says so ("Controls · none").
    for (QWidget* w = controlsBlock_->parentWidget(); w; w = w->parentWidget()) {
        if (auto* section = qobject_cast<PropertySection*>(w)) {
            section->setProperty("emptySummary", sliders.empty() ? tr("none") : QString());
            if (!section->expanded()) section->setExpanded(false);
            break;
        }
    }
    if (sliders.empty()) {
        auto* none = new QLabel(tr("No sliders yet: in the Graph Editor, right-click a param > Drive with Slider."), controlsBlock_);
        none->setProperty("role", "hint");
        none->setWordWrap(true);
        grid->addWidget(none, 0, 0, 1, 2);
        return;
    }
    int row = 0;
    for (const auto& c : sliders) {
        // The control's name inside its field, the block's whole width.
        auto* s = rowSlider(c.min, c.max, 3, (c.max - c.min) / 100.0, theme::purple());
        s->setParent(controlsBlock_);
        s->setObjectName(QStringLiteral("control_") + qs(c.name));
        // A control's name as a label: its first letter capitalized ("frizz": Frizz).
        QString caption = qs(c.name);
        if (!caption.isEmpty()) caption[0] = caption[0].toUpper();
        s->setCaption(caption);
        s->setValue(c.value);
        s->setToolTip(tr("The Control node %1's value (its slider spans %2 to %3; values past it are not clamped)")
                          .arg(qs(c.node))
                          .arg(c.min)
                          .arg(c.max));
        const std::string name = c.name;
        connect(s, &ValueSlider::valueChanged, this, [this, name](double v) {
            if (!document_ || !document_->setControlValue(name, v)) return;
            reevaluate(true);
            refreshTitle();
        });
        connect(s, &ValueSlider::released, this, [this] {
            if (document_) reevaluate();
        });
        grid->addWidget(s, row, 0, 1, 2);
        ++row;
    }
    // A folded Controls card says its first slider in its title (the summary, now the sliders are there).
    for (QWidget* w = controlsBlock_->parentWidget(); w; w = w->parentWidget()) {
        if (auto* section = qobject_cast<PropertySection*>(w)) {
            if (!section->expanded()) section->setExpanded(false);
            break;
        }
    }
}

// ---- The groom's HairColor ---------------------------------------------------------------------------

void MainWindow::editGroomColor(const std::string& param, double value, bool live) {
    const std::string node = hairColorNode();
    if (!document_ || node.empty()) return;
    if (live && !groomColorDragging_) {
        groomColorDragging_ = true;
        groomColorBefore_ = document_->paramOrDefault(node, param);
    }
    const std::string error = document_->setParam(node, param, value, !live && !groomColorDragging_);
    if (!error.empty()) {
        groomColorDragging_ = false;
        report(QString::fromStdString(error));
        refreshGroomColor();
        return;
    }
    if (!live && groomColorDragging_) {
        groomColorDragging_ = false;
        document_->recordEdit(node, param, groomColorBefore_, document_->paramOrDefault(node, param));
    }
    if (live) reevaluate(true);
    else graphEdited();
}

void MainWindow::pickGroomColor(const std::string& param, const RGB& c, bool live) {
    const std::string node = hairColorNode();
    if (!document_ || node.empty()) return;
    const nlohmann::json value = {c[0], c[1], c[2]};
    if (live && !groomColorDragging_) {
        groomColorDragging_ = true;
        groomColorBefore_ = document_->paramOrDefault(node, param);
    }
    std::string error = document_->setParam(node, param, value, !live && !groomColorDragging_);
    if (error.empty() && !live && groomColorDragging_) {
        groomColorDragging_ = false;
        document_->recordEdit(node, param, groomColorBefore_, document_->paramOrDefault(node, param));
    }
    // A tip color picked while the tips are at 0 strength raises them to 1, so the pick shows.
    if (error.empty() && !live && param == "tipColor") {
        const nlohmann::json strength = document_->paramOrDefault(node, "tipStrength");
        if (strength.is_number() && strength.get<double>() <= 0.0) error = document_->setParam(node, "tipStrength", 1.0, true);
    }
    if (!error.empty()) {
        groomColorDragging_ = false;
        report(QString::fromStdString(error));
        refreshGroomColor();
        return;
    }
    if (live) reevaluate(true);
    else graphEdited();
}

void MainWindow::chooseGroomMode(const std::string& mode) {
    const std::string node = hairColorNode();
    if (!document_ || node.empty()) return;
    const std::string error = document_->setParam(node, "mode", mode, true);
    if (!error.empty()) report(QString::fromStdString(error));
    graphEdited();
}

// ---- Locked ------------------------------------------------------------------------------------------

void MainWindow::setLocked(bool on) {
    if (locked_->isChecked() != on) {
        locked_->setChecked(on);  // comes back here through the toggle
        return;
    }
    if (on && viewport_->toolMode() == Viewport::ToolMode::Brush) viewport_->setToolMode(Viewport::ToolMode::Camera);
    if (on) notify(tr("The groom is locked: brushes and part strokes leave it as it is (Properties > Groom > Locked)"));
}

// ---- Looking through a reference photo -------------------------------------------------------------

void MainWindow::lookThroughPhoto(int index, bool on) {
    OrbitCamera& camera = viewport_->camera();
    if (!on || index < 0 || index >= photos_->count()) {
        if (lookStore_->isActive()) {
            lookStore_->stop();
            storeLookThroughCamera();
        }
        camera.leaveLookThrough();
        lookPhoto_.clear();
        photos_->setLookingThrough({});
        refreshPhotoBackdrop();
        viewport_->syncView();
        viewport_->update();
        return;
    }
    const QSize size = photos_->imageSize(index);
    std::optional<RefCamera> c = photos_->camera(index);
    if (!c && photos_->placeCamera(index)) c = photos_->camera(index);  // never lined up: in front of the groom
    if (!c) {
        report(tr("%1 has no size: import it again").arg(photos_->name(index)));
        photos_->setLookingThrough(lookPhoto_);
        return;
    }
    if (lookStore_->isActive() && lookPhoto_ != photos_->name(index)) {  // another photo: the one looked through keeps its tumble
        lookStore_->stop();
        storeLookThroughCamera();
    }
    const PhotosPanel::Display display = photos_->display(index);
    const QVector3D eye(static_cast<float>(c->pose.position[0]), static_cast<float>(c->pose.position[1]), static_cast<float>(c->pose.position[2]));
    // The orbit's pivot: the groom's center along the view (else its distance from the camera).
    const Bounds b = sceneBounds();
    float pivot = 10.0f;
    if (b.valid) {
        const QVector3D center = QVector3D(b.lo.x + b.hi.x, b.lo.y + b.hi.y, b.lo.z + b.hi.z) * 0.5f;
        pivot = std::max((center - eye).length(), 1e-3f);
    }
    camera.setLookThrough(eye, quaternionOf(c->pose.rotation), c->focalPx, size.width(), size.height(), pivot, display.locked);
    lookPhoto_ = photos_->name(index);
    photos_->setLookingThrough(lookPhoto_);
    refreshPhotoBackdrop();
    viewport_->renderer().invalidateAccumulation();
    viewport_->syncView();
    viewport_->update();
}

void MainWindow::refreshPhotoBackdrop() {
    const int index = photos_->lookingIndex();
    if (index < 0 || lookPhoto_.isEmpty()) {
        if (!lookPhoto_.isEmpty()) {
            // The photo looked through went (removed, renamed elsewhere): back to the camera before.
            viewport_->camera().leaveLookThrough();
            lookPhoto_.clear();
            photos_->setLookingThrough({});
        }
        viewport_->renderer().clearPhoto();
        if (headless_) headless_->renderer.clearPhoto();
        viewport_->update();
        return;
    }
    const PhotosPanel::Display d = photos_->display(index);
    OrbitCamera& camera = viewport_->camera();
    camera.setLookThroughLocked(d.locked);
    // A solve or another camera stored: the view follows it.
    if (const std::optional<RefCamera> c = photos_->camera(index)) {
        const QVector3D eye(static_cast<float>(c->pose.position[0]), static_cast<float>(c->pose.position[1]), static_cast<float>(c->pose.position[2]));
        if ((eye - camera.lookThroughEye()).length() > 1e-5f || !qFuzzyCompare(quaternionOf(c->pose.rotation), camera.lookThroughRotation())) {
            const QSize size = photos_->imageSize(index);
            camera.setLookThrough(eye, quaternionOf(c->pose.rotation), c->focalPx, size.width(), size.height(), camera.distance(), d.locked);
        }
    }
    GroomRenderer::Photo photo;
    if (d.visible) {
        photo.image = photos_->picture(index);
        photo.key = photo.image.cacheKey();
    }
    photo.opacity = static_cast<float>(d.opacity);
    photo.front = d.front;
    viewport_->renderer().setPhoto(photo);
    if (headless_) headless_->renderer.setPhoto(photo);
    viewport_->renderer().invalidateAccumulation();
    viewport_->syncView();
    viewport_->update();
}

void MainWindow::storeLookThroughCamera() {
    const int index = photos_->lookingIndex();
    const OrbitCamera& camera = viewport_->camera();
    if (index < 0 || !camera.lookingThrough() || camera.lookThroughLocked()) return;
    std::optional<RefCamera> c = photos_->camera(index);
    if (!c) return;
    const QVector3D eye = camera.lookThroughEye();
    c->pose.position = {eye.x(), eye.y(), eye.z()};
    c->pose.rotation = matrixOf(camera.lookThroughRotation());
    photos_->setCamera(index, *c);
}

}  // namespace groomlab::app
