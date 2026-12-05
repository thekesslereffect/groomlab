// SPDX-License-Identifier: Apache-2.0
#include "brush_panel.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <tuple>

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTextDocumentFragment>
#include <QToolButton>
#include <QVBoxLayout>

#include <nlohmann/json.hpp>

#include "groomlab/editor/tool_settings.h"
#include "groomlab/brush_alpha.h"
#include "groomlab/brush_catalog.h"

#include "alpha_picker.h"
#include "brush_session.h"
#include "card_parts.h"
#include "glass.h"
#include "graph_presets.h"
#include "groom_document.h"
#include "param_editors.h"
#include "theme.h"
#include "tube_panel.h"

namespace groomlab::app {

namespace {

const ui::Definitions& defs() { return ui::Definitions::shipped(); }
QString qs(const std::string& s) { return QString::fromStdString(s); }

QString settingLabel(const char* id) {
    const groomlab::BrushSettingSpec* spec = brushSettingSpec(id);
    return spec ? qs(spec->label) : QString::fromLatin1(id);
}

QString settingHint(const char* id) {
    const groomlab::BrushSettingSpec* spec = brushSettingSpec(id);
    return spec ? qs(spec->hint) : QString();
}

// A text of the Groom Tools (palette.json's texts): the app's own words when "labels" has them.
QString text(const char* name) {
    const ui::json* t = defs().find(std::string("palette/texts/labels/") + ui::kHost + "/" + name);
    if (!t) t = defs().find(std::string("palette/texts/") + name);
    return t && t->is_string() ? qs(t->get<std::string>()) : QString();
}

QLabel* hintLabel(const QString& text, QWidget* parent) {
    auto* label = new QLabel(text, parent);
    label->setWordWrap(true);
    label->setProperty("role", "hint");
    return label;
}

// A row's name in a label column (combos and toggles only: Stamp, Place, Mirror).
QHBoxLayout* labeledRow(QVBoxLayout* into, const QString& name, QWidget* parent) {
    // A field row (the style sheet's propField, as Properties'): the name inside at its left, the
    // controls after it, flat in the field.
    auto* box = new QFrame(parent);
    box->setProperty("role", "propField");
    box->setMinimumHeight(theme::rowHeight());
    auto* row = new QHBoxLayout(box);
    row->setContentsMargins(8, 0, 2, 0);
    row->setSpacing(6);
    auto* label = new QLabel(name, box);
    label->setProperty("role", "propLabel");
    label->setMinimumWidth(58);
    row->addWidget(label);
    into->addWidget(box);
    return row;
}

void collectBlocks(const QLayout* layout, const QWidget* top, std::vector<std::string>& out) {
    for (int i = 0; i < layout->count(); ++i) {
        QLayoutItem* item = layout->itemAt(i);
        if (QWidget* w = item->widget()) {
            if (w->isHidden()) continue;
            if (auto* block = qobject_cast<CardBlock*>(w)) out.push_back(block->title().toStdString());
            else if (w->layout()) collectBlocks(w->layout(), top, out);
        } else if (QLayout* inner = item->layout()) {
            collectBlocks(inner, top, out);
        }
    }
}

}  // namespace

std::function<void(double)> BrushPanel::numberSetter(const char* id, bool whole) {
    // A setting written by its id, as every host sets it (the editor's setToolSetting: one parser).
    return [this, id, whole](double v) {
        setToolSetting(session_->settings(), id, whole ? nlohmann::json(std::lround(v)) : nlohmann::json(v));
    };
}

std::function<void(bool)> BrushPanel::switchSetter(const char* id) {
    return [this, id](bool on) { setToolSetting(session_->settings(), id, on); };
}

BrushPanel::BrushPanel(QWidget* parent) : QFrame(parent) {
    setObjectName(QStringLiteral("toolCard"));
    setProperty("role", "toolCard");
    card_ = new QVBoxLayout(this);
    card_->setContentsMargins(10, 6, 10, 10);  // the card's padding (a card, as Properties' sections)
    card_->setSpacing(4);

    // ---- The header: the tool's icon and name (setTool), the card's title.
    {
        auto* head = new QHBoxLayout();
        head->setContentsMargins(0, 2, 0, 4);
        head->setSpacing(8);
        toolIcon_ = new QLabel(this);
        toolIcon_->setObjectName(QStringLiteral("toolCardIcon"));
        toolIcon_->setFixedSize(18, 18);
        head->addWidget(toolIcon_);
        toolTitle_ = new QLabel(this);
        toolTitle_->setObjectName(QStringLiteral("toolCardTitle"));
        toolTitle_->setStyleSheet(QStringLiteral("color: %1; font-size: 13px; font-weight: 600;").arg(theme::text().name()));
        head->addWidget(toolTitle_);
        // What the next stroke edits: the picked group on the base groom or a corrective (in the
        // accent), Paint's map (setEditing).
        editing_ = new QLabel(this);
        editing_->setObjectName(QStringLiteral("toolCardEditing"));
        editing_->setTextFormat(Qt::RichText);
        editing_->setStyleSheet(QStringLiteral("color: %1; font-size: 12px;").arg(theme::textDim().name()));
        editing_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        editing_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        head->addWidget(editing_, 1);
        card_->addLayout(head);
        toolHint_ = new QLabel(this);
        toolHint_->setObjectName(QStringLiteral("toolCardHint"));
        toolHint_->setWordWrap(true);
        toolHint_->setStyleSheet(QStringLiteral("color: %1; font-size: 12px; padding-bottom: 4px;").arg(theme::textDim().name()));
        toolHint_->hide();
        card_->addWidget(toolHint_);
    }

    // ---- Brush: how the stroke feels.
    brush_ = new CardBlock(text("brushBlock"), this);
    brush_->setObjectName(QStringLiteral("brushBlock"));
    brush_->titleLabel()->hide();  // (the card's header names the tool: no "Brush" over its first block)
    QVBoxLayout* rows = brush_->rows();
    radius_ = slider(rows, "radius", settingLabel("radius"), [this] { return session_->settings().screenRadius; },
                     numberSetter("radius"),
                     withShortcut(tr("Screen pixels: the circle's radius on screen, whatever the zoom (middle-drag sets it too)"), "brush.radius"));
    radius_->setObjectName(QStringLiteral("radius"));
    radius_->setFixedHeight(theme::rowHeight() + 4);  // the brush's two numbers: the card's tallest fields
    radius_->setFormat([](double v) { return QString::number(std::lround(v)) + QStringLiteral(" px"); });
    strength_ = slider(rows, "strength", settingLabel("strength"), [this] { return session_->settings().brush.strength; },
                       numberSetter("strength"),
                       withShortcut(settingHint("strength") + tr(" (Shift+middle-drag sets it too)"), "brush.strength"));
    strength_->setObjectName(QStringLiteral("strength"));
    strength_->setFixedHeight(theme::rowHeight() + 4);
    // Falloff as the catalog names it in both hosts: 0 hard to the edge, 1 soft from the center
    // (the core's hardness is 1 - falloff).
    // More settings (folded): what most strokes never change. Its rows fill in below.
    moreBody_ = new QWidget(this);
    moreRows_ = new QVBoxLayout(moreBody_);
    moreRows_->setContentsMargins(0, 0, 0, 0);
    moreRows_->setSpacing(4);
    falloff_ = slider(moreRows_, "falloff", settingLabel("falloff"), [this] { return 1.0 - session_->settings().brush.hardness; },
                      numberSetter("falloff"), settingHint("falloff"));
    falloff_->setObjectName(QStringLiteral("falloff"));
    falloff_->setFixedHeight(theme::rowHeight() + 4);
    smooth_ = slider(moreRows_, "smoothStrength", settingLabel("smoothStrength"), [this] { return session_->settings().smoothStrength; },
                     numberSetter("smoothStrength"), settingHint("smoothStrength"));
    smooth_->setObjectName(QStringLiteral("smoothStrength"));
    {
        // The stroke's switches: one row of pills in a fixed order (a pill never moves between
        // tools): Mirror first, Pressure, Keep off scalp, Front facing only, Stretch for Comb, Straighten for Smooth,
        // Whole faces for Paint (setWholeFaces). Each pill its text's width, wrapping left to right
        // (the Simple layout's Chip). The row sits under the brush's numbers (setTool).
        FlowLayout* toggles = nullptr;
        toggles_ = pillRow(this, &toggles);
        toggles_->setObjectName(QStringLiteral("brushToggles"));
        togglesFlow_ = toggles;
        const groomlab::BrushSettingSpec* spec = brushSettingSpec("symmetry");
        const QString mirrorTip = withShortcut(spec ? qs(spec->hint) : QString(), "brush.symmetry");
        symmetry_ = makePill(QStringLiteral("\u21C6 ") + tr("Mirror"), mirrorTip + tr(". While it is on, a red line on the scalp shows the "
                                                                                    "mirror plane; More settings: across what"), this);
        symmetry_->setObjectName(QStringLiteral("symmetryOn"));
        toggles->addWidget(symmetry_);
        auto toggle = [this, toggles](const char* id, const QString& label, std::function<bool()> get, std::function<void(bool)> set) {
            QToolButton* c = chip(toggles, label, std::move(get), std::move(set), settingHint(id));
            pillStyle(c);
            c->setObjectName(QString::fromLatin1(id));
            return c;
        };
        pressure_ = toggle("pressure", tr("Pressure"), [this] { return session_->settings().pressure; }, switchSetter("pressure"));
        collide_ = toggle("collide", tr("Keep off scalp"), [this] { return session_->settings().brush.collide; }, switchSetter("collide"));
        // Front facing only: brushes and Select skip what the scalp hides (off: through the head).
        frontFacing_ = toggle("frontFacingOnly", settingLabel("frontFacingOnly"), [this] { return session_->settings().maskByScalp; },
                              switchSetter("frontFacingOnly"));
        stretch_ = toggle("stretch", tr("Stretch"), [this] { return session_->settings().brush.stretch; }, switchSetter("stretch"));
        // Stretch's points: added and taken out as a guide grows and shrinks (Snake Hook), or kept.
        stretchPoints_ = toggle("stretchAddsPoints", settingLabel("stretchAddsPoints"),
                                [this] { return session_->settings().brush.stretchAddsPoints; }, switchSetter("stretchAddsPoints"));
        stretchPoints_->setEnabled(stretch_->isChecked());
        connect(stretch_, &QToolButton::toggled, stretchPoints_, &QWidget::setEnabled);
        straighten_ = toggle("straighten", tr("Straighten"), [this] { return session_->settings().brush.straighten; },
                             switchSetter("straighten"));
        wholeFaces_ = makePill(QString(), QString(), this);
        setWholeGuides(false);  // (Whole faces; Whole guides on a guide map)
        wholeFaces_->setObjectName(QStringLiteral("chip_paintWholeFaces"));
        wholeFaces_->hide();  // (Paint's, once the maps panel's switch is given: setWholeFaces)
        toggles->addWidget(wholeFaces_);
        // The app's own Propagate and Pointwise: switch rows in More.
        propagate_ = switchSetting(moreRows_, tr("Propagate"), [this] { return session_->settings().brush.propagate; },
                                   switchSetter("propagate"),
                                   tr("Also edit the locked descendants (children that keep their own shape)"));
        propagate_->setObjectName(QStringLiteral("propagate"));
        pointwise_ = switchSetting(moreRows_, tr("Pointwise"), [this] { return session_->settings().brush.pointwise; },
                                   switchSetter("pointwise"),
                                   tr("Paint a per-point layer along the guide instead of one value per guide"));
        pointwise_->setObjectName(QStringLiteral("pointwise"));
        // The curves as chips, which open an editor (a chevron says so): in More.
        FlowLayout* chips = nullptr;
        curveChips_ = chipRow(moreBody_, &chips);
        curveChips_->setObjectName(QStringLiteral("brushChips"));
        moreRows_->addWidget(curveChips_);
        auto* ramps = new QVBoxLayout();
        ramps->setContentsMargins(0, 0, 0, 0);
        ramps->setSpacing(4);
        curve(chips, ramps, "falloffProfile", tr("Falloff curve"), "[[0, 1], [0.5, 0.56], [1, 0]]",
              [this] { return session_->settings().falloffProfileJson(); }, [this](const std::string& v) { setToolSetting(session_->settings(), "falloffProfile", v); });
        falloffCurve_ = findChild<QToolButton*>(QStringLiteral("falloffProfile"));
        falloffRamp_ = findChild<QWidget*>(QStringLiteral("falloffProfileCurve"));
        curve(chips, ramps, "strengthProfile", tr("Root to tip"), "[[0, 0.25], [1, 1]]",
              [this] { return session_->settings().strengthProfileJson(); }, [this](const std::string& v) { setToolSetting(session_->settings(), "strengthProfile", v); });
        strengthCurve_ = findChild<QToolButton*>(QStringLiteral("strengthProfile"));
        strengthRamp_ = findChild<QWidget*>(QStringLiteral("strengthProfileCurve"));
        moreRows_->addLayout(ramps);
    }
    card_->addWidget(brush_);
    card_->addWidget(toggles_);

    // ---- Paint: the maps panel's Mode, Value + Fill and color (setPaintControls). What a stroke
    // paints comes first, right under the header (untitled: the header names the tool); Brush
    // follows it, titled, the alpha stamp at its end (setTool).
    if (shippedBrushAlphaDir().empty()) setShippedBrushAlphaDir(shippedAlphaFolder());
    paint_ = new CardBlock(tr("Paint"), this);
    paint_->setObjectName(QStringLiteral("paintBlock"));
    paintSlot_ = new QVBoxLayout();
    paintSlot_->setContentsMargins(0, 0, 0, 0);
    paintSlot_->setSpacing(4);
    paint_->rows()->addLayout(paintSlot_);
    alphaBox_ = new QWidget(moreBody_);
    alphaBox_->setObjectName(QStringLiteral("alphaBox"));
    {
        auto* column = new QVBoxLayout(alphaBox_);
        column->setContentsMargins(0, 0, 0, 0);
        column->setSpacing(4);
        QHBoxLayout* row = labeledRow(column, tr("Stamp"), alphaBox_);
        alpha_ = new AlphaPicker(alphaBox_);
        alpha_->setToolTip(settingHint("alpha"));
        row->addWidget(alpha_, 1);
        connect(alpha_, &AlphaPicker::changed, this, [this](const QString& path) {
            alphaOptions_->setVisible(!path.isEmpty());
            if (updating_ || !session_) return;
            try {
                session_->settings().setAlpha(path.toStdString());
            } catch (const std::exception&) {
                alpha_->setPath({}, false);
                session_->settings().setAlpha({});
            }
            edited();
        });
        refreshers_.push_back([this] { alpha_->setPath(session_->settings().alphaPath, false); });
        alphaOptions_ = new QWidget(alphaBox_);
        auto* options = new QVBoxLayout(alphaOptions_);
        options->setContentsMargins(0, 0, 0, 0);
        options->setSpacing(4);
        QHBoxLayout* turn = labeledRow(options, tr("Turn"), alphaOptions_);
        alphaRotation_ = new QComboBox(alphaOptions_);
        alphaRotation_->setObjectName(QStringLiteral("alphaRotation"));
        for (const auto& [name, label, tip] : {std::tuple<const char*, QString, QString>{"fixed", tr("Fixed"), tr("Every stamp at the angle")},
                                               {"stroke", tr("Follow Stroke"), tr("Each stamp turned the way the stroke goes, plus the angle")},
                                               {"random", tr("Random"), tr("Each stamp at a random angle")}}) {
            alphaRotation_->addItem(label, QString::fromLatin1(name));
            alphaRotation_->setItemData(alphaRotation_->count() - 1, tip, Qt::ToolTipRole);
        }
        turn->addWidget(alphaRotation_, 1);
        connect(alphaRotation_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) {
            const std::string name = alphaRotation_->currentData().toString().toStdString();
            alphaAngle_->setEnabled(name != "random");
            if (updating_ || !session_) return;
            session_->settings().setAlphaRotation(name);
            edited();
        });
        refreshers_.push_back([this] {
            alphaRotation_->setCurrentIndex(std::max(0, alphaRotation_->findData(qs(session_->settings().alphaRotationName()))));
            alphaAngle_->setEnabled(session_->settings().alphaRotation != BrushToolSettings::AlphaRotation::Random);
        });
        alphaAngle_ = slider(options, "alphaAngle", tr("Stamp angle"), [this] { return session_->settings().alphaAngle; },
                             numberSetter("alphaAngle"),
                             tr("The alpha's angle in degrees, counterclockwise (Follow Stroke: added to the stroke's way)"));
        alphaAngle_->setObjectName(QStringLiteral("alphaAngle"));
        alphaAngle_->setFormat([](double v) { return QString::number(std::lround(v)) + QStringLiteral("°"); });
        alphaSpacing_ = slider(options, "alphaSpacing", tr("Stamp spacing"), [this] { return 100.0 * session_->settings().alphaSpacing; },
                               [this](double v) { session_->settings().setAlphaSpacing(static_cast<float>(v / 100.0)); },
                               tr("How far apart the stamps fall along a stroke, in percent of the brush's diameter: low for a smooth "
                                  "trail, 100 and up for separate stamps"),
                               100.0);
        alphaSpacing_->setObjectName(QStringLiteral("alphaSpacing"));
        alphaSpacing_->setFormat([](double v) { return QString::number(std::lround(v)) + QStringLiteral("%"); });
        QCheckBox* invert = switchSetting(options, tr("Invert"), [this] { return session_->settings().alphaInvert; },
                                          switchSetter("alphaInvert"),
                                          tr("Paint where the alpha is black instead"));
        invert->setObjectName(QStringLiteral("alphaInvert"));
        column->addWidget(alphaOptions_);
    }
    moreRows_->addWidget(alphaBox_);  // the brush's stamp, in More under its curves
    // Shown for Paint on a scalp map (a guide map takes no alpha), its rows while one is picked.
    refreshers_.push_back([this] {
        const groomlab::BrushEntry* entry = tool_.empty() ? nullptr : brushEntry(tool_);
        alphaBox_->setVisible(entry && entry->hasSetting("alpha") && session_->settings().paintKind != "guides");
        alphaOptions_->setVisible(!alpha_->path().empty());
    });
    card_->insertWidget(card_->indexOf(brush_), paint_);  // above Brush

    // ---- New guides (Place, Draw).
    newGuides_ = new CardBlock(tr("New guides"), this);
    newGuides_->setObjectName(QStringLiteral("newGuidesBox"));
    rows = newGuides_->rows();
    ValueSlider* length = slider(rows, "length", tr("Length"), [this] { return session_->settings().place.length; },
                                 numberSetter("length"),
                                 tr("New guides' length (standing, or without neighbors to match)"));
    length->setObjectName(QStringLiteral("newGuideLength"));
    ValueSlider* segments = slider(rows, "segments", tr("Segments"), [this] { return double(session_->settings().place.segments); },
                                   numberSetter("segments", true),
                                   tr("Points along each new guide"));
    segments->setObjectName(QStringLiteral("segments"));
    spacing_ = slider(moreRows_, "spacing", settingLabel("spacing"), [this] { return session_->settings().place.spacing; },
                      numberSetter("spacing"),
                      tr("Place many: no new root closer than this to another of the group"));
    spacing_->setObjectName(QStringLiteral("spacing"));
    {
        QCheckBox* match = switchSetting(rows, tr("Match nearby"), [this] { return session_->settings().place.matchNeighbors; },
                                         switchSetter("matchNeighbors"),
                                         tr("New guides take the shape, length and painted maps of the nearest guides: the group's own, "
                                            "or the groups around it while it has none. Off: they stand straight up, with no maps"));
        match->setObjectName(QStringLiteral("matchNearby"));
        soloNew_ = settingSwitch(moreRows_, "soloNewGuides", tr("Solo new"), [this] { return session_->settings().place.soloNewGuides; },
                                 switchSetter("soloNewGuides"));
        placeCollide_ = switchSetting(rows, tr("Keep off scalp"), [this] { return session_->settings().brush.collide; },
                                      switchSetter("collide"), settingHint("collide"));
        placeCollide_->setObjectName(QStringLiteral("placeCollide"));
    }
    card_->addWidget(newGuides_);

    // ---- Paints (Shape): what it paints on the tubes (choices.tubeChannel), one at a time.
    paints_ = new CardBlock(settingLabel("tubeChannel"), this);
    paints_->setObjectName(QStringLiteral("tubeChannelBox"));
    paints_->setToolTip(settingHint("tubeChannel"));
    {
        FlowLayout* chips = nullptr;
        paints_->rows()->addWidget(segmentRow(paints_, &chips));
        auto* group = new QButtonGroup(paints_);
        group->setExclusive(true);
        for (const ui::json& item : defs().choices("tubeChannel")) {
            const std::string value = item.value("value", std::string());
            QToolButton* c = makeChip(qs(item.value("label", std::string())), qs(item.value("tip", std::string())), paints_);
            c->setProperty("channel", qs(value));
            c->setObjectName(QStringLiteral("tubeChannel_") + qs(value));
            group->addButton(c);
            tubeChannels_.push_back(c);
            chips->addWidget(c);
            connect(c, &QToolButton::clicked, this, [this, value] {
                if (updating_ || !session_) return;
                try {
                    setToolSetting(session_->settings(), "tubeChannel", value);
                } catch (const std::invalid_argument&) {
                    return;
                }
                edited();
            });
        }
        refreshers_.push_back([this] {
            const QString current = QString::fromLatin1(tubeChannelName(session_->settings().brush.tubeChannel));
            for (QToolButton* c : tubeChannels_) c->setChecked(c->property("channel").toString() == current);
            if (tubes_) tubes_->showFillChannel();
        });
    }
    // Over the brush (Maya's Tube card: the levels' row, then what it paints), untitled.
    paints_->titleLabel()->hide();
    card_->insertWidget(card_->indexOf(brush_), paints_);

    // ---- Evens out (Smooth): curve, length, shape or all (choices.smoothMode), one at a time.
    evens_ = new CardBlock(settingLabel("smoothMode"), this);
    evens_->setObjectName(QStringLiteral("smoothModeBox"));
    evens_->setToolTip(settingHint("smoothMode"));
    {
        FlowLayout* chips = nullptr;
        evens_->rows()->addWidget(segmentRow(evens_, &chips));
        auto* group = new QButtonGroup(evens_);
        group->setExclusive(true);
        for (const ui::json& item : defs().choices("smoothMode")) {
            const std::string value = item.value("value", std::string());
            QToolButton* c = makeChip(qs(item.value("label", std::string())), qs(item.value("tip", std::string())), evens_);
            c->setProperty("smoothMode", qs(value));
            c->setObjectName(QStringLiteral("smoothMode_") + qs(value));
            group->addButton(c);
            smoothModes_.push_back(c);
            chips->addWidget(c);
            connect(c, &QToolButton::clicked, this, [this, value] {
                if (updating_ || !session_) return;
                try {
                    setToolSetting(session_->settings(), "smoothMode", value);
                } catch (const std::invalid_argument&) {
                    return;
                }
                edited();
            });
        }
        refreshers_.push_back([this] {
            const QString current = QString::fromLatin1(smoothModeName(session_->settings().brush.smoothMode));
            for (QToolButton* c : smoothModes_) c->setChecked(c->property("smoothMode").toString() == current);
        });
    }
    card_->addWidget(evens_);

    // ---- Erases: what Erase removes, and a short note (the whole of it in the tip).
    erases_ = new CardBlock(settingLabel("erases"), this);
    erases_->setObjectName(QStringLiteral("eraseBox"));
    erases_->setToolTip(tr("What the Erase brush removes where it passes (one undo step)"));
    {
        FlowLayout* chips = nullptr;
        erases_->rows()->addWidget(chipRow(erases_, &chips));
        for (const auto& [label, field] : std::vector<std::pair<QString, bool BrushToolSettings::*>>{
                 {tr("Guides"), &BrushToolSettings::eraseGuides}, {tr("Parts"), &BrushToolSettings::eraseParts}, {tr("Flow"), &BrushToolSettings::eraseFlow}}) {
            QToolButton* c = chip(chips, label, [this, field = field] { return session_->settings().*field; },
                                  [this, field = field](bool on) { session_->settings().*field = on; });
            c->setObjectName(QStringLiteral("erase") + label);
        }
    }
    card_->addWidget(erases_);

    // ---- Keys (Length Keys): the selected key, Apply and Cancel.
    keys_ = new CardBlock(settingLabel("lengthKeys"), this);
    keys_->setObjectName(QStringLiteral("lengthKeysBox"));
    {
        lengthClear_ = makeGhost(tr("Clear"), tr("Delete every key"), keys_);
        lengthClear_->setObjectName(QStringLiteral("lengthClear"));
        keys_->addAction(lengthClear_);
        rows = keys_->rows();
        auto field = [this, rows](const char* name, const QString& caption, double max, double low, double high, const QString& tip) {
            auto* s = new ValueSlider(keys_);
            s->setObjectName(QString::fromLatin1(name));
            s->setCaption(caption);
            s->setRange(0.0, max);
            s->setLimits(low, high);
            s->setDecimals(3);
            s->setFill(theme::sliderFill(theme::blue()));
            s->setToolTip(tip);
            rows->addWidget(s);
            return s;
        };
        lengthScale_ = field("lengthScale", tr("Key scale"), 3.0, 0.001, 1000.0,
                             tr("The selected key's scale: guides at it take their length times this (1: kept as they are, a hold), "
                                "blending smoothly toward the other keys (right-drag the key up or down in the viewport to set it there)"));
        lengthKey_ = field("lengthKey", tr("Key length"), 50.0, 0.0001, 1e6,
                           tr("The length the selected key gives the guide nearest it (its scale set to match)"));
        FlowLayout* chips = nullptr;
        rows->addWidget(segmentRow(keys_, &chips, tr("Guides")));
        auto* group = new QButtonGroup(keys_);
        group->setExclusive(true);
        for (const ui::json& item : defs().choices("lengthChange")) {
            const std::string value = item.value("value", std::string());
            QToolButton* c = makeChip(qs(item.value("label", std::string())), qs(item.value("tip", std::string())), keys_);
            c->setObjectName(QStringLiteral("lengthChange_") + qs(value));
            c->setProperty("change", qs(value));
            group->addButton(c);
            chips->addWidget(c);
            lengthChanges_.push_back(c);
            connect(c, &QToolButton::clicked, this, [this, value] {
                const LengthChange change = lengthChangeFromName(value);
                lengthsEdit("change", [change](LengthKeyTool& lk, StrokeHost& h, const BrushToolSettings& s) { lk.setChange(h, s, change); });
            });
        }
        auto* row = new QHBoxLayout();
        row->setContentsMargins(0, 2, 0, 0);
        row->setSpacing(4);
        lengthDeleteKey_ = makeGhost(tr("Delete key"), tr("Delete the selected key (or Ctrl+click it in the viewport)"), keys_);
        lengthDeleteKey_->setObjectName(QStringLiteral("lengthDeleteKey"));
        lengthCancel_ = new QPushButton(tr("Cancel"), keys_);
        lengthCancel_->setObjectName(QStringLiteral("lengthCancel"));
        lengthCancel_->setToolTip(tr("Drop the changes since the last Apply: the guides and keys as they were (Esc)"));
        lengthApply_ = new QPushButton(tr("Apply"), keys_);
        lengthApply_->setObjectName(QStringLiteral("lengthApply"));
        lengthApply_->setProperty("role", "primary");
        lengthApply_->setToolTip(tr("Set the guides to the lengths shown (one undo step; Enter); the keys stay with the groom at x1 to place again"));
        row->addWidget(lengthDeleteKey_);
        row->addStretch(1);
        row->addWidget(lengthCancel_);
        row->addWidget(lengthApply_);
        rows->addLayout(row);
        lengthStatus_ = hintLabel(QString(), keys_);
        lengthStatus_->setObjectName(QStringLiteral("lengthStatus"));
        rows->addWidget(lengthStatus_);

        connect(lengthScale_, &ValueSlider::valueChanged, this, [this](double v) {
            lengthsEdit("scale", [v](LengthKeyTool& lk, StrokeHost& h, const BrushToolSettings& s) { lk.setKeyScale(h, s, float(v)); });
        });
        connect(lengthKey_, &ValueSlider::valueChanged, this, [this](double v) {
            lengthsEdit("length", [v](LengthKeyTool& lk, StrokeHost& h, const BrushToolSettings& s) { lk.setKeyLength(h, s, float(v)); });
        });
        connect(lengthDeleteKey_, &QPushButton::clicked, this, [this] {
            lengthsEdit("delete key", [](LengthKeyTool& lk, StrokeHost& h, const BrushToolSettings& s) { lk.deleteKey(h, s); });
        });
        connect(lengthClear_, &QPushButton::clicked, this, [this] {
            lengthsEdit("clear", [](LengthKeyTool& lk, StrokeHost& h, const BrushToolSettings& s) { lk.clear(h, s); });
        });
        connect(lengthCancel_, &QPushButton::clicked, this, [this] {
            lengthsEdit("cancel", [](LengthKeyTool& lk, StrokeHost& h, const BrushToolSettings&) { lk.cancel(h); });
        });
        connect(lengthApply_, &QPushButton::clicked, this, [this] {
            lengthsEdit("apply", [](LengthKeyTool& lk, StrokeHost& h, const BrushToolSettings& s) { lk.apply(h, s); }, true);
        });
        refreshers_.push_back([this] {
            if (tool_ != "lengths") return;
            LengthKeyTool& lk = session_->lengths();
            std::size_t count = 0;
            float scale = 1.0f, length = 0.0f;
            const int key = lk.activeKey();
            session_->editLengths("keys", [&](LengthKeyTool& t, StrokeHost& h, const BrushToolSettings& s) {
                const LengthKeySet& set = t.keys(h);
                count = set.keys.size();
                if (key >= 0 && key < static_cast<int>(count)) {
                    scale = set.keys[key].scale;
                    length = t.keyLength(h, s, key);
                }
            });
            const bool hasKey = key >= 0 && key < static_cast<int>(count);
            if (hasKey) {
                lengthScale_->setValue(scale);
                lengthKey_->setValue(length);
            }
            const QString change = QString::fromLatin1(lengthChangeName(lk.change));
            for (QToolButton* c : lengthChanges_) c->setChecked(c->property("change").toString() == change);
            for (QWidget* w : {static_cast<QWidget*>(lengthScale_), static_cast<QWidget*>(lengthKey_), static_cast<QWidget*>(lengthDeleteKey_)}) {
                w->setEnabled(hasKey);
            }
            lengthClear_->setEnabled(count > 0);
            lengthApply_->setEnabled(lk.edited());
            lengthCancel_->setEnabled(lk.edited());
            lengthStatus_->setText(count == 0     ? tr("Click on the scalp to place a key.")
                                   : lk.edited() ? tr("%1 keys. Previewing: Apply sets the guides.").arg(count)
                                                 : tr("%1 keys. Right-drag a key to scale the guides round it.").arg(count));
        });
    }
    card_->addWidget(keys_);

    // ---- Flow: what a click or drag lays, the count, Clear all.
    flow_ = new CardBlock(settingLabel("flow"), this);
    flow_->setObjectName(QStringLiteral("flowBox"));
    {
        clearFlow_ = makeGhost(tr("Clear all"), qs(defs().get("actions/flow.deleteAll").value("tip", std::string())), flow_);
        clearFlow_->setObjectName(QStringLiteral("clearFlow"));
        clearFlow_->setEnabled(false);
        connect(clearFlow_, &QPushButton::clicked, this, &BrushPanel::clearFlowRequested);
        flow_->addAction(clearFlow_);
        const ui::json& choice = defs().get("choices/flowSink");
        QHBoxLayout* row = labeledRow(flow_->rows(), qs(choice.value("label", std::string("Place"))), flow_);
        flowSink_ = new QComboBox(flow_);
        flowSink_->setObjectName(QStringLiteral("flowSink"));
        flowSink_->setToolTip(qs(choice.value("tip", std::string())));
        for (const ui::json& item : defs().choices("flowSink")) {
            flowSink_->addItem(qs(item.value("label", std::string())), qs(item.value("value", std::string())));
            flowSink_->setItemData(flowSink_->count() - 1, qs(item.value("tip", std::string())), Qt::ToolTipRole);
        }
        row->addWidget(flowSink_, 1);
        // Where the arrows live (on the groom) and how many.
        flowCount_ = hintLabel(flowCountText(0, 0), flow_);
        flowCount_->setObjectName(QStringLiteral("flowCount"));
        flowCount_->setToolTip(tr("The flow arrows and sinks kept on the groom (the Flow node lays the strands along them)"));
        flow_->rows()->addWidget(flowCount_);
        flowHint_ = hintLabel(QString(), flow_);
        flow_->rows()->addWidget(flowHint_);
        // Mirror to Other Side (issue 105): filled from the window's bindings (setBindings).
        flowButtons_ = new QWidget(flow_);
        auto* flowButtons = new QHBoxLayout(flowButtons_);
        flowButtons->setContentsMargins(0, 0, 0, 0);
        flowButtons->setSpacing(4);
        flow_->rows()->addWidget(flowButtons_);
        auto showHint = [this] { flowHint_->setText(text(flowSink_->currentData().toString().isEmpty() ? "flowArrows" : "flowSinks")); };
        connect(flowSink_, &QComboBox::currentIndexChanged, this, [this, showHint](int) {
            showHint();
            if (updating_ || !session_) return;
            setToolSetting(session_->settings(), "flowSink", flowSink_->currentData().toString().toStdString());
            edited();
        });
        refreshers_.push_back([this, showHint] {
            const int index = flowSink_->findData(qs(session_->settings().flowSink));
            flowSink_->setCurrentIndex(std::max(index, 0));
            showHint();
        });
        showHint();
    }
    card_->addWidget(flow_);

    // ---- Clone: Pick Source (the next click copies, as Ctrl+click does), Reset, the source's
    // count, and whether copies replace the guides where they land.
    clone_ = new CardBlock(settingLabel("clone"), this);
    clone_->setObjectName(QStringLiteral("cloneBox"));
    clone_->setToolTip(settingHint("clone"));
    {
        QHBoxLayout* row = new QHBoxLayout();
        clonePick_ = new QPushButton(tr("Pick Source"), clone_);
        clonePick_->setObjectName(QStringLiteral("clonePickSource"));
        clonePick_->setCheckable(true);
        clonePick_->setToolTip(tr("The next click in the viewport copies the guides rooted in the brush circle "
                                  "(Ctrl+click does the same any time)"));
        connect(clonePick_, &QPushButton::toggled, this, [this](bool on) {
            if (updating_ || !session_) return;
            applyToolSettings(session_->tool(), {{"clonePickSource", on}});  // (every host's: tool_settings.h)
            refresh();
        });
        cloneReset_ = new QPushButton(tr("Reset"), clone_);
        cloneReset_->setObjectName(QStringLiteral("cloneReset"));
        cloneReset_->setToolTip(tr("Let the source go, ready for a new pick (a Ctrl+click off the model, or picking "
                                   "another tool, does the same)"));
        connect(cloneReset_, &QPushButton::clicked, this, [this] {
            if (!session_) return;
            applyToolSettings(session_->tool(), {{"cloneReset", true}});
            refresh();
        });
        row->addWidget(clonePick_, 1);
        row->addWidget(cloneReset_, 1);
        clone_->rows()->addLayout(row);
        cloneCount_ = hintLabel(QString(), clone_);
        cloneCount_->setObjectName(QStringLiteral("cloneCount"));
        cloneCount_->setToolTip(tr("The guides the source holds (their children come along)"));
        clone_->rows()->addWidget(cloneCount_);
        settingSwitch(clone_->rows(), "cloneReplace", tr("Replace"), [this] { return session_->settings().cloneReplace; },
                      switchSetter("cloneReplace"));
        refreshers_.push_back([this] {
            BrushTool& tool = session_->tool();
            tool.syncClone();  // (another tool: the source let go)
            const std::size_t n = tool.clip().guides.size();
            clonePick_->setChecked(tool.captureArmed());
            cloneReset_->setEnabled(n > 0 || tool.captureArmed());
            cloneCount_->setText(n == 0 ? tr("No source yet: Ctrl+click over guides")
                                        : tr("Source: %n guide(s)", nullptr, static_cast<int>(n)));
        });
    }
    card_->addWidget(clone_);

    // ---- Parts: the next part's name and the parts drawn so far.
    parts_ = new CardBlock(settingLabel("parts"), this);
    parts_->setObjectName(QStringLiteral("partsBox"));
    {
        QHBoxLayout* row = labeledRow(parts_->rows(), tr("Name"), parts_);
        partName_ = new QLineEdit(parts_);
        partName_->setObjectName(QStringLiteral("partName"));
        partName_->setToolTip(tr("Name for the next part (made unique)"));
        row->addWidget(partName_, 1);
        connect(partName_, &QLineEdit::editingFinished, this, [this] {
            if (updating_ || !session_) return;
            const std::string name = partName_->text().trimmed().toStdString();
            setToolSetting(session_->settings(), "partName", name);  // ("": part)
            edited();
        });
        refreshers_.push_back([this] { partName_->setText(qs(session_->settings().partName)); });
        partList_ = new QListWidget(parts_);
        partList_->setObjectName(QStringLiteral("partList"));
        partList_->setFixedHeight(76);
        partList_->setToolTip(tr("The parts the Part brush drew (a Part node parts the hair along them)"));
        parts_->rows()->addWidget(partList_);
        partButtons_ = new QWidget(parts_);
        auto* buttons = new QHBoxLayout(partButtons_);
        buttons->setContentsMargins(0, 0, 0, 0);
        buttons->setSpacing(4);
        parts_->rows()->addWidget(partButtons_);
    }
    card_->addWidget(parts_);

    // ---- The tubes' blocks (setTubes).
    tubeSlot_ = new QVBoxLayout();
    tubeSlot_->setContentsMargins(0, 0, 0, 0);
    tubeSlot_->setSpacing(0);
    card_->addLayout(tubeSlot_);

    // ---- Applies to: what the brush shapes (no heading of its own), Mirror.
    applies_ = new CardBlock(text("appliesBlock"), this);
    applies_->setObjectName(QStringLiteral("appliesBlock"));
    {
        FlowLayout* chips = nullptr;
        actsOn_ = chipRow(moreBody_, &chips, tr("Applies to"));
        actsOn_->setObjectName(QStringLiteral("targetsBox"));
        actsOn_->setToolTip(tr("What the brush shapes where it passes: guides, part lines, flow arrows and sinks (Comb slides and lays "
                               "arrows along the stroke; Swing turns arrows and whorls; Length sizes whorls; Smooth and Attract "
                               "shape both; Cut splits parts)"));
        for (const auto& [label, field] : std::vector<std::pair<QString, bool BrushToolSettings::*>>{
                 {tr("Guides"), &BrushToolSettings::brushGuides}, {tr("Parts"), &BrushToolSettings::brushParts}, {tr("Flow"), &BrushToolSettings::brushFlow}}) {
            QToolButton* c = chip(chips, label, [this, field = field] { return session_->settings().*field; },
                                  [this, field = field](bool on) { session_->settings().*field = on; });
            c->setObjectName(QStringLiteral("target") + label);
        }
        // Mirror across what (the switch is the toggles row's Mirror chip): World X and Topology
        // as every host offers them; World Y and Z the app's own, with the world plane's center.
        mirrorRow_ = new QWidget(moreBody_);
        auto* mirror = new QVBoxLayout(mirrorRow_);
        mirror->setContentsMargins(0, 0, 0, 0);
        mirror->setSpacing(4);
        const groomlab::BrushSettingSpec* spec = brushSettingSpec("symmetry");
        const QString tip = withShortcut(spec ? qs(spec->hint) : QString(), "brush.symmetry");
        QHBoxLayout* row = labeledRow(mirror, tr("Mirror across"), mirrorRow_);
        symmetryMode_ = new QComboBox(mirrorRow_);
        symmetryMode_->setObjectName(QStringLiteral("symmetry"));
        symmetryMode_->setToolTip(tip);
        for (const ui::json& item : defs().choices("symmetry")) {
            symmetryMode_->addItem(qs(item.value("label", std::string())), qs(item.value("value", std::string())));
            symmetryMode_->setItemData(symmetryMode_->count() - 1, qs(item.value("tip", std::string())), Qt::ToolTipRole);
            if (item.value("value", std::string()) == "x") {
                symmetryMode_->addItem(tr("World Y"), QStringLiteral("y"));
                symmetryMode_->setItemData(symmetryMode_->count() - 1, tr("Across the plane y = center"), Qt::ToolTipRole);
                symmetryMode_->addItem(tr("World Z"), QStringLiteral("z"));
                symmetryMode_->setItemData(symmetryMode_->count() - 1, tr("Across the plane z = center"), Qt::ToolTipRole);
            }
        }
        symmetryMode_->setEnabled(false);
        connect(symmetry_, &QToolButton::toggled, this, [this](bool) { symmetryEdited(); });
        connect(symmetryMode_, &QComboBox::currentIndexChanged, this, [this](int) { symmetryEdited(); });
        row->addWidget(symmetryMode_, 1);
        symmetryCenter_ = new ValueSlider(mirrorRow_);
        symmetryCenter_->setObjectName(QStringLiteral("symmetryCenter"));
        symmetryCenter_->setCaption(tr("Center"));
        symmetryCenter_->setRange(-10.0, 10.0);
        symmetryCenter_->setLimits(-1e6, 1e6);
        symmetryCenter_->setDecimals(3);
        symmetryCenter_->setFill(theme::sliderFill(theme::blue()));
        symmetryCenter_->setToolTip(tr("Where the world plane sits along its axis (0: the origin)"));
        connect(symmetryCenter_, &ValueSlider::valueChanged, this, [this](double v) {
            if (updating_ || !session_) return;
            setToolSetting(session_->settings(), "symmetryCenter", v);
            edited();
        });
        mirror->addWidget(symmetryCenter_);
        // More's order: Falloff, Smooth, Mirror across, Applies to, the curves, the stamp,
        // Spacing, Solo new, the app's Propagate and Pointwise, the new guides' tube.
        moreRows_->insertWidget(moreRows_->indexOf(smooth_) + 1, mirrorRow_);
        moreRows_->insertWidget(moreRows_->indexOf(mirrorRow_) + 1, actsOn_);
        for (QWidget* w : {static_cast<QWidget*>(spacing_), rowOf(soloNew_), rowOf(propagate_), rowOf(pointwise_)}) {
            moreRows_->removeWidget(w);
            moreRows_->addWidget(w);
        }
    }
    applies_->hide();  // (its rows: the toggles row and More)
    card_->addWidget(applies_);
    more_ = new Section(tr("More settings"), moreBody_, false, this);
    more_->setObjectName(QStringLiteral("moreSettings"));
    card_->insertWidget(card_->indexOf(tubeSlot_), more_);  // (the Tube tool's selected tubes last)

    setTool({});
    setEnabled(false);
}

double BrushPanel::lengthScale() const {
    const GroomDocument* document = session_ ? session_->document() : nullptr;
    const std::optional<double> size = document ? scalpSizeOf(*document) : std::nullopt;
    return size ? brushLengthScale(*size) : 1.0;  // (the core's rule, brush_catalog.h)
}

ValueSlider* BrushPanel::slider(QVBoxLayout* into, const char* id, const QString& label, std::function<double()> get,
                                std::function<void(double)> set, const QString& tip, double shown) {
    const groomlab::BrushSettingSpec spec = *brushSettingSpec(id);
    auto* editor = new ValueSlider(this);
    // The spec's span and limits at `scale` field units per unit of the spec's, as many digits shown.
    auto fit = [editor, spec](double scale) {
        editor->setRange(spec.softMin * scale, spec.softMax * scale);
        editor->setLimits(spec.min * scale, spec.max * scale);
        editor->setDecimals(std::clamp(spec.decimals - static_cast<int>(std::lround(std::log10(scale))), 0, 8));
    };
    fit(shown);
    editor->setInteger(spec.kind == groomlab::BrushSettingKind::Int);
    if (spec.unit == "length") {
        // A length's span is the spec's on a scalp of the size it is written for: on this groom, as
        // much bigger as its scalp is (before the value is shown: refreshers_ run in order).
        refreshers_.push_back([this, fit, shown, fitted = 1.0]() mutable {
            const double k = lengthScale();
            if (k == fitted) return;  // (a span the user widened by typing stays while the groom's size does)
            fitted = k;
            fit(shown * k);
        });
    }
    editor->setFill(theme::sliderFill(theme::blue()));
    editor->setCaption(label);
    if (!tip.isEmpty()) editor->setToolTip(tip);
    into->addWidget(editor);
    connect(editor, &ValueSlider::valueChanged, this, [this, set](double v) {
        if (updating_ || !session_) return;
        set(v);
        edited();
    });
    refreshers_.push_back([editor, get] { editor->setValue(get()); });
    return editor;
}

QToolButton* BrushPanel::chip(FlowLayout* into, const QString& label, std::function<bool()> get, std::function<void(bool)> set, const QString& tip) {
    QToolButton* c = makeChip(label, tip, this);
    into->addWidget(c);
    connect(c, &QToolButton::toggled, this, [this, set](bool on) {
        if (updating_ || !session_) return;
        set(on);
        edited();
    });
    refreshers_.push_back([c, get] { c->setChecked(get()); });
    return c;
}

QCheckBox* BrushPanel::switchSetting(QVBoxLayout* into, const QString& label, std::function<bool()> get, std::function<void(bool)> set,
                                     const QString& tip) {
    // A field row with the switch at its end (every host's switch row); setRowVisible shows or
    // hides the whole row.
    auto* box = new QCheckBox(label, this);
    box->setToolTip(tip);
    into->addWidget(switchRow(this, box));
    connect(box, &QCheckBox::toggled, this, [this, set](bool on) {
        if (updating_ || !session_) return;
        set(on);
        edited();
    });
    refreshers_.push_back([box, get] { box->setChecked(get()); });
    return box;
}

QCheckBox* BrushPanel::settingSwitch(QVBoxLayout* into, const char* id, const QString& label, std::function<bool()> get,
                                     std::function<void(bool)> set) {
    QCheckBox* box = switchSetting(into, label, std::move(get), std::move(set), settingHint(id));
    box->setObjectName(QString::fromLatin1(id));
    return box;
}

void BrushPanel::setRowVisible(QWidget* control, bool visible) {
    // A switch row's frame (switchRow: the control's parent).
    QWidget* row = control->parentWidget() && control->parentWidget()->property("role").toString() == QStringLiteral("propField")
                       ? control->parentWidget()
                       : control;
    row->setVisible(visible);
}

void BrushPanel::curve(FlowLayout* chips, QVBoxLayout* editors, const std::string& setting, const QString& label, const std::string& start,
                       std::function<std::string()> get, std::function<void(const std::string&)> set) {
    const QString hint = settingHint(setting.c_str());
    QToolButton* on = makeChip(label + QStringLiteral("  ▾"), hint, this);
    on->setProperty("disclosure", true);  // opens an editor below: outlined, not a toggle's fill
    on->setObjectName(qs(setting));
    chips->addWidget(on);
    auto* holder = new QWidget(this);
    holder->setObjectName(qs(setting) + QStringLiteral("Curve"));
    auto* column = new QVBoxLayout(holder);
    column->setContentsMargins(0, 2, 0, 0);
    column->setSpacing(2);
    auto* name = new QLabel(setting == "falloffProfile" ? tr("Falloff: center to edge") : tr("Strength: root to tip"), holder);
    name->setProperty("role", "chipLabel");
    column->addWidget(name);
    auto* editor = new RampEditor(holder);
    editor->setValue(nlohmann::json::parse(start));
    editor->setToolTip(hint + tr(" (right-click: presets)"));
    column->addWidget(editor);
    holder->setVisible(false);
    editors->addWidget(holder);
    auto push = [this, on, editor, set] {
        if (updating_ || !session_) return;
        try {
            set(on->isChecked() ? editor->value().dump() : std::string());
        } catch (const std::invalid_argument&) {
            return;
        }
        edited();
    };
    connect(on, &QToolButton::toggled, this, [on, label, holder, push](bool checked) {
        on->setText(label + (checked ? QStringLiteral("  ▴") : QStringLiteral("  ▾")));  // the editor opens below
        holder->setVisible(checked);
        push();
    });
    connect(editor, &RampEditor::edited, this, [push](bool live) {
        if (!live) push();
    });
    refreshers_.push_back([on, holder, editor, get] {
        const std::string json = get();
        on->setChecked(!json.empty());
        holder->setVisible(!json.empty());
        if (!json.empty()) editor->setValue(nlohmann::json::parse(json, nullptr, false));
    });
}

void BrushPanel::edited() { emit settingsChanged(); }

void BrushPanel::setSession(BrushSession* session) {
    session_ = session;
    setEnabled(session_ != nullptr);
    refresh();
}

void BrushPanel::setTubes(TubePanel* tubes) {
    tubes_ = tubes;
    tubeSlot_->addWidget(tubes);
    paints_->rows()->addWidget(tubes->fillRow());  // (Fill under what the Tube brush paints: issue #135)
    setTool(tool_);
}

void BrushPanel::setPaintControls(QWidget* controls) {
    paintSlot_->addWidget(controls);
    controls->show();
}

void BrushPanel::setSubtitle(const QString& text) {
    toolHint_->setText(text);
    toolHint_->setVisible(!text.isEmpty());
}

QAbstractButton* BrushPanel::symmetryBox() const { return symmetry_; }

void BrushPanel::setEditing(const QString& richText) {
    editing_->setText(richText);
    editing_->setToolTip(QTextDocumentFragment::fromHtml(richText).toPlainText());
}

QString BrushPanel::editing() const { return QTextDocumentFragment::fromHtml(editing_->text()).toPlainText(); }

void BrushPanel::setTitleTip(const QString& tip) {
    toolTitle_->setToolTip(tip);
    toolIcon_->setToolTip(tip);
}

void BrushPanel::setWholeFaces(QCheckBox* box) {
    // The maps panel's switch (it carries the setting) drives and follows the toggles row's chip.
    wholeFacesBox_ = box;
    if (QWidget* row = rowOf(box); row && row != box) row->hide();
    else box->hide();
    connect(wholeFaces_, &QToolButton::toggled, box, [box](bool on) {
        if (box->isChecked() != on) box->setChecked(on);
    });
    connect(box, &QCheckBox::toggled, wholeFaces_, [this](bool on) {
        const QSignalBlocker block(wholeFaces_);
        wholeFaces_->setChecked(on);
    });
    wholeFaces_->setChecked(box->isChecked());
    setTool(tool_);
}

void BrushPanel::setWholeGuides(bool guides) {
    wholeFaces_->setText(guides ? tr("Whole guides") : tr("Whole faces"));
    wholeFaces_->setToolTip(guides ? tr("The brush fills each guide it reaches all the way, root to tip, no falloff: masks by guide "
                                         "(Shift+drag still smooths)")
                                   : tr("The brush fills the scalp's faces under it all the way, no falloff: masks by face (Shift+drag "
                                         "still smooths)"));
}

QWidget* BrushPanel::rowOf(QWidget* control) {
    QWidget* parent = control ? control->parentWidget() : nullptr;
    return parent && parent->property("role").toString() == QStringLiteral("propField") ? parent : control;
}

void BrushPanel::setTool(const std::string& id) {
    tool_ = id;
    const groomlab::BrushEntry* entry = id.empty() ? nullptr : brushEntry(id);
    auto uses = [entry](const char* setting) { return entry && entry->hasSetting(setting); };
    hasSettings_ = entry != nullptr;
    toolTitle_->setText(entry ? QString::fromStdString(entry->label) : QString());
    toolIcon_->setPixmap(entry ? tintedIcon(QStringLiteral(":/groomlab/icons/groomLab_%1.svg").arg(QString::fromStdString(entry->icon)),
                                            theme::accentInk(), 18, devicePixelRatioF())
                               : QPixmap());
    // Brush: the radius and strength (the rest in More).
    const bool brush = uses("radius");
    radius_->setVisible(brush);
    strength_->setVisible(brush && uses("strength"));  // (Clone: a circle, no strength or falloff)
    falloff_->setVisible(brush && uses("falloff"));
    smooth_->setVisible(uses("smoothStrength"));
    pressure_->setVisible(uses("pressure"));
    collide_->setVisible(uses("collide"));
    frontFacing_->setVisible(uses("frontFacingOnly"));
    falloffCurve_->setVisible(uses("falloffProfile"));
    strengthCurve_->setVisible(uses("strengthProfile"));
    curveChips_->setVisible(uses("falloffProfile") || uses("strengthProfile"));
    if (!uses("falloffProfile")) falloffRamp_->hide();
    if (!uses("strengthProfile")) strengthRamp_->hide();
    setRowVisible(propagate_, uses("strengthProfile"));  // the shaping brushes (the app's own)
    setRowVisible(pointwise_, uses("map") && id == "paint");
    brush_->setVisible(brush);
    brush_->titleLabel()->setVisible(false);  // (the card's header names the tool)
    // The strength's span: -1..1 for the tools that work both ways, else 0..1 (Maya's).
    if (entry) {
        const groomlab::BrushSettingSpec* strength = brushSettingSpec("strength");
        strength_->setRange(entry->signedStrength ? -strength->softMax : strength->softMin, strength->softMax);
        strength_->setCaption(entry->signedStrength ? tr("Strength (±)") : settingLabel("strength"));
    }
    // The tool's own block.
    paint_->setVisible(uses("map"));
    paint_->titleLabel()->setVisible(id != "paint");  // (the Paint card's header says it)
    newGuides_->setVisible(uses("newGuides"));
    spacing_->setVisible(uses("spacing"));
    setRowVisible(soloNew_, uses("newGuides"));
    setRowVisible(placeCollide_, false);  // (the toggles row's Keep off scalp)
    stretch_->setVisible(uses("stretch"));
    stretchPoints_->setVisible(uses("stretchAddsPoints"));
    stretchPoints_->setEnabled(stretch_->isChecked());
    straighten_->setVisible(uses("straighten"));
    wholeFaces_->setVisible(wholeFacesBox_ && uses("map"));
    paints_->setVisible(uses("tubeChannel"));
    evens_->setVisible(uses("smoothMode"));
    erases_->setVisible(uses("erases"));
    keys_->setVisible(uses("lengthKeys"));
    flow_->setVisible(uses("flow"));
    clone_->setVisible(uses("clone"));
    parts_->setVisible(uses("parts"));
    // The Tube and Roots brushes (the levels' row, "tubeLevels"): the tubes' blocks on the card
    // (Tube: Profile and Selected tubes; Roots: the root block); Place's and Draw's new-guide tube
    // in More.
    const bool roots = uses("rootTubes");
    const bool tubeTool = uses("tubeLevels") && (uses("tubeChannel") || roots);  // (the Tube and Roots brushes)
    // Comb: the levels' row alone, on a groom with tube levels or root tubes (#132).
    const bool levelsOnly = uses("tubeLevels") && !tubeTool && tubes_ && tubes_->hasTubes();
    if (tubes_) {
        const bool edits = tubeTool;
        QVBoxLayout* home = edits ? tubeSlot_ : moreRows_;
        if (home->indexOf(tubes_) < 0) {
            if (QLayout* was = tubes_->parentWidget() ? tubes_->parentWidget()->layout() : nullptr) was->removeWidget(tubes_);
            tubeSlot_->removeWidget(tubes_);
            moreRows_->removeWidget(tubes_);
            home->addWidget(tubes_);
            tubes_->setParent(edits ? this : moreBody_);
        }
        tubes_->setVisible(uses("newGuides") || edits);
        tubes_->setMode(roots ? TubePanel::Mode::Roots : edits ? TubePanel::Mode::Edit : TubePanel::Mode::New);
        // The levels' row: right under the card's header (what both brushes work on); back in the
        // tubes' panel otherwise.
        QWidget* levels = tubes_->levelsBlock();
        auto* tubeColumn = qobject_cast<QVBoxLayout*>(tubes_->layout());
        const bool onCard = edits || levelsOnly;
        if (onCard && card_->indexOf(levels) < 0) {
            if (tubeColumn) tubeColumn->removeWidget(levels);
            card_->insertWidget(card_->indexOf(toolHint_) + 1, levels);
        } else if (!onCard && card_->indexOf(levels) >= 0 && tubeColumn) {
            card_->removeWidget(levels);
            tubeColumn->insertWidget(1, levels);
        }
        levels->setVisible(onCard);
    }
    // The toggles row (Mirror first) and More: what the tool uses.
    symmetry_->setVisible(uses("symmetry"));
    actsOn_->setVisible(uses("targets") && id != "shape");
    mirrorRow_->setVisible(uses("symmetry"));
    applies_->setVisible(false);
    bool anyToggle = false;
    for (QAbstractButton* b : {static_cast<QAbstractButton*>(symmetry_), static_cast<QAbstractButton*>(pressure_), static_cast<QAbstractButton*>(collide_),
                               static_cast<QAbstractButton*>(frontFacing_),
                               static_cast<QAbstractButton*>(stretch_), static_cast<QAbstractButton*>(stretchPoints_),
                               static_cast<QAbstractButton*>(straighten_), static_cast<QAbstractButton*>(wholeFaces_)}) {
        anyToggle = anyToggle || !b->isHidden();
    }
    toggles_->setVisible(entry && anyToggle);
    togglesFlow_->invalidate();
    bool anyMore = false;
    for (int i = 0; i < moreRows_->count(); ++i) {
        QWidget* w = moreRows_->itemAt(i)->widget();
        if (w && !w->isHidden()) anyMore = true;
        if (QLayout* l = moreRows_->itemAt(i)->layout()) {
            for (int k = 0; k < l->count(); ++k) {
                if (l->itemAt(k)->widget() && !l->itemAt(k)->widget()->isHidden()) anyMore = true;
            }
        }
    }
    more_->setVisible(entry && anyMore);
    refresh();
}

std::vector<std::string> BrushPanel::blockTitles() const {
    std::vector<std::string> out;
    if (!isHidden()) collectBlocks(layout(), this, out);
    return out;
}

void BrushPanel::lengthsEdit(const char* what, const std::function<void(LengthKeyTool&, StrokeHost&, const BrushToolSettings&)>& fn, bool applies) {
    if (updating_ || !session_) return;
    session_->editLengths(what, fn);
    refresh();
    if (!session_->lastError().empty()) lengthStatus_->setText(qs(session_->lastError()));
    if (applies) emit guidesEdited();
    else emit lengthsPreviewed();
}

void BrushPanel::refresh() {
    if (!session_) return;
    updating_ = true;
    for (const auto& r : refreshers_) r();
    refreshSymmetry();
    updating_ = false;
}

void BrushPanel::refreshSymmetry() {
    const std::string name = session_->settings().symmetryName();
    const bool on = name != "none";
    const QSignalBlocker a(symmetry_), b(symmetryMode_);
    symmetry_->setChecked(on);
    if (on) {
        const int index = symmetryMode_->findData(qs(name));
        if (index >= 0) symmetryMode_->setCurrentIndex(index);
    }
    symmetryMode_->setEnabled(on);  // (off: the choice waits, as Maya's)
    symmetryCenter_->setVisible(on && name != "topology");
    symmetryCenter_->setValue(session_->settings().brush.mirrorCenter);
}

void BrushPanel::symmetryEdited() {
    symmetryMode_->setEnabled(symmetry_->isChecked());
    if (updating_ || !session_) return;
    const std::string name = symmetry_->isChecked() ? symmetryMode_->currentData().toString().toStdString() : std::string("none");
    setToolSetting(session_->settings(), "symmetry", name);
    updating_ = true;
    refreshSymmetry();
    updating_ = false;
    edited();
}

void BrushPanel::setParts(const std::vector<std::string>& names) {
    const QString current = partList_->currentItem() ? partList_->currentItem()->text() : QString();
    const QSignalBlocker blocker(partList_);
    partList_->clear();
    for (const std::string& name : names) partList_->addItem(qs(name));
    const auto found = partList_->findItems(current, Qt::MatchExactly);
    if (!found.isEmpty()) partList_->setCurrentItem(found.front());
    else if (partList_->count() > 0) partList_->setCurrentRow(partList_->count() - 1);
    for (QPushButton* b : partButtons_->findChildren<QPushButton*>()) b->setEnabled(partList_->count() > 0);
}

QString BrushPanel::flowCountText(std::size_t arrows, std::size_t sinks) {
    if (arrows == 0 && sinks == 0) return tr("No flow arrows yet");
    return tr("%1 arrow%2 · %3 sink%4")
        .arg(arrows)
        .arg(arrows == 1 ? QString() : QStringLiteral("s"))
        .arg(sinks)
        .arg(sinks == 1 ? QString() : QStringLiteral("s"));
}

void BrushPanel::setFlowCount(std::size_t arrows, std::size_t sinks) {
    flowCount_->setText(flowCountText(arrows, sinks));
    clearFlow_->setEnabled(arrows + sinks > 0);
}

std::string BrushPanel::selectedPart() const { return partList_->currentItem() ? partList_->currentItem()->text().toStdString() : std::string(); }

void BrushPanel::setBindings(const ui::Bindings& bindings) {
    for (QPushButton* b : partButtons_->findChildren<QPushButton*>()) delete b;
    for (QPushButton* b : flowButtons_->findChildren<QPushButton*>()) delete b;
    ui::ResolveOptions options;
    options.state.reset();  // an action bar: every entry, enabled by its binding
    options.keep = [&bindings](const std::string& id) { return bindings.count(id) > 0; };
    // The Parts block: Remove, Clear All, then Mirror -X to +X, +X to -X (issue 105); the Flow
    // block: its Mirror buttons.
    for (const auto& [path, row, prefix] : {std::tuple{"lists/parts/bar", partButtons_, "parts_"},
                                            std::tuple{"lists/parts/mirror", partButtons_, "parts_"},
                                            std::tuple{"lists/flow/mirror", flowButtons_, "flow_"}}) {
        for (const ui::Item& item : defs().resolve(defs().get(path), options)) {
            if (item.kind != ui::Item::Kind::Action) continue;
            auto* b = new QPushButton(qs(item.label), row);
            b->setObjectName(QLatin1String(prefix) + qs(item.id).section(QLatin1Char('.'), 1));
            b->setToolTip(qs(item.tip));
            if (row == partButtons_) b->setEnabled(partList_->count() > 0);
            const ui::Binding binding = bindings.at(item.id);
            connect(b, &QPushButton::clicked, this, [binding] { binding.trigger(nullptr, false); });
            row->layout()->addWidget(b);
        }
    }
}

}  // namespace groomlab::app
