// SPDX-License-Identifier: Apache-2.0
#include "param_panel.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <map>
#include <set>
#include <utility>

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFrame>
#include <QGridLayout>
#include <QIcon>
#include <QLayoutItem>
#include <QHBoxLayout>
#include <QLabel>
#include <QRegularExpression>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QScrollArea>
#include <QResizeEvent>
#include <QSettings>
#include <QSpinBox>
#include <QSignalBlocker>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include "definitions.h"
#include "glass.h"
#include "groom_document.h"
#include "param_editors.h"
#include "theme.h"
#include "groomlab/graph_io.h"
#include "groomlab/param_conditions.h"
#include "groomlab/instances.h"
#include "groomlab/scales.h"
#include "groomlab/node_catalog.h"
#include "groomlab/simulation.h"
#include "groomlab/strand_geometry.h"

namespace groomlab::app {

using nlohmann::json;

namespace {

// A number param's slider spans 0 to a range that fits its default (twice it, at least 1); a
// negative default spans both sides. A value typed past it widens the span, so the slider is
// a convenience, not a limit.
std::pair<double, double> sliderRange(double defaultValue) {
    const double magnitude = std::max(1.0, std::abs(defaultValue) * 2.0);
    return defaultValue < 0.0 ? std::make_pair(-magnitude, magnitude) : std::make_pair(0.0, magnitude);
}

QString shortJson(const json& value) {
    QString text = QString::fromStdString(value.dump());
    if (text.size() > 60) text = text.left(57) + QStringLiteral("...");
    return text;
}

QString prettyName(const std::string& name) {
    // melaninRedness -> Melanin redness: every host's label (node_catalog.h paramLabel).
    return QString::fromStdString(paramLabel(name));
}

// A layer stack's param of layer k (field_ops.cpp layerSpecs: layerK, layerKOn, layerKMode,
// layerKOpacity): k and which part, 0 for any other ("layers" too).
int layerOfParam(const std::string& name, std::string* part) {
    if (name.rfind("layer", 0) != 0 || name.size() < 6 || !std::isdigit(static_cast<unsigned char>(name[5]))) return 0;
    std::size_t end = 5;
    while (end < name.size() && std::isdigit(static_cast<unsigned char>(name[end]))) ++end;
    const std::string rest = name.substr(end);
    if (rest != "" && rest != "On" && rest != "Mode" && rest != "Opacity") return 0;
    if (part) *part = rest;
    return std::stoi(name.substr(5, end - 5));
}

}  // namespace

// How a number shows: the spec's unit (graph.h ParamSpec::unit) as a suffix, a fraction as a
// percentage, with the spec's decimals (its "decimals": the same in every host; as a percentage
// two fewer, 0 to 1; degrees 1) and the trailing zeros dropped when shown. Lengths, widths and
// densities in the unit Edit > Units picks (unitChoice; by default every host's: cm, µm, /cm²);
// the units and their factors are every host's (engine/ui/choices.json: unitLength, unitWidth,
// unitDensity, unitFixed, unitPerTime).
namespace {
const char* unitList(const std::string& kind) {
    if (kind == "length") return "unitLength";
    if (kind == "width") return "unitWidth";
    if (kind == "density") return "unitDensity";
    return nullptr;
}
}  // namespace

std::vector<UnitChoice> unitChoices(const std::string& kind) {
    std::vector<UnitChoice> out;
    if (const char* list = unitList(kind)) {
        for (const json& c : ui::Definitions::shipped().choices(list)) {
            out.push_back({c.value("value", std::string()), c.value("label", std::string()), c.value("factor", 1.0)});
        }
    }
    return out;
}

std::string unitChoice(const std::string& kind) {
    const char* list = unitList(kind);
    const std::string fallback =
        list ? ui::Definitions::shipped().get("choices").at(list).value("default", std::string("scene")) : std::string("scene");
    const std::string key = QSettings()
                                .value(QStringLiteral("units/") + QString::fromStdString(kind), QString::fromStdString(fallback))
                                .toString()
                                .toStdString();
    for (const UnitChoice& c : unitChoices(kind)) {
        if (c.key == key) return key;
    }
    return fallback;
}

void setUnitChoice(const std::string& kind, const std::string& key) {
    QSettings().setValue(QStringLiteral("units/") + QString::fromStdString(kind), QString::fromStdString(key));
}

namespace {

// The picked unit of a kind ({1, ""}: scene units, bare).
UnitChoice pickedUnit(const std::string& kind) {
    const std::string key = unitChoice(kind);
    if (key != "scene") {
        for (const UnitChoice& c : unitChoices(kind)) {
            if (c.key == key) return c;
        }
    }
    return {"scene", "", 1.0};
}

}  // namespace

DisplayUnit displayUnit(const std::string& unit, bool integer, int specDecimals) {
    const int decimals = specDecimals >= 0 ? specDecimals : 3;
    if (unit == "length" || unit == "width" || unit == "density" || unit == "perLength") {
        // Real units when picked: the decimals follow the factor (0.006 cm reads 60 µm).
        UnitChoice c = pickedUnit(unit == "perLength" ? "length" : unit);
        if (unit == "perLength" && c.key != "scene") c = {c.key, "/" + c.label, 1.0 / c.factor};
        if (c.key == "scene" || integer) return {1.0, QString(), decimals};
        const int shift = static_cast<int>(std::lround(std::log10(c.factor)));
        return {c.factor, QStringLiteral(" ") + QString::fromStdString(c.label), std::clamp(decimals - shift, 0, 6)};
    }
    // The fixed units (unitFixed): a word after a space, a sign (%, °) right after the number.
    for (const json& c : ui::Definitions::shipped().choices("unitFixed")) {
        if (c.value("value", std::string()) != unit) continue;
        const QString label = QString::fromStdString(c.value("label", std::string()));
        const QString suffix = !label.isEmpty() && label.at(0).isLetter() ? QStringLiteral(" ") + label : label;
        if (unit == "fraction") return integer ? DisplayUnit{1.0, QString(), decimals} : DisplayUnit{c.value("factor", 100.0), suffix, std::clamp(decimals - 2, 0, 1)};
        if (unit == "angle") return {c.value("factor", 1.0), suffix, 1};
        return {c.value("factor", 1.0), suffix, unit == "pixels" && integer ? 0 : decimals};
    }
    return {1.0, QString(), decimals};
}

namespace {

const std::string kAdvanced = kAdvancedSection;

// Whether a showWhen's (or unitWhen's) own part holds: the core's rule (param_conditions.h), so a
// 3.0 stored for an int param reads "3" here as in the Graph Editors.
bool conditionHolds(const json& condition, const json& value) { return groomlab::conditionHolds(condition, value); }

// Folded sections by operator type and section, for the session (Advanced folded unless opened).
std::map<std::pair<std::string, std::string>, bool>& foldedSections() {
    static std::map<std::pair<std::string, std::string>, bool> folded;
    return folded;
}

}  // namespace

ParamPanel::ParamPanel(QWidget* parent) : QWidget(parent) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 6, 6, 6);
    // Its own spacing, not the platform style's (Windows' varies with the widgets' kinds), so
    // sizeHint's sum is the height the rows take: the form never scrolls at the panel's own height.
    layout->setSpacing(6);
    title_ = new QLabel(tr("No node"), this);
    title_->setStyleSheet(QStringLiteral("font-weight: bold"));
    title_->hide();  // shown with a node
    // The title, and Upgrade beside it for a node saved with an older behaviour of its operator.
    auto* titleRow = new QHBoxLayout();
    titleRow->setContentsMargins(0, 0, 0, 0);
    titleRow->setSpacing(8);
    titleRow->addWidget(title_, 1);
    upgrade_ = new RoundButton(this);
    upgrade_->setObjectName(QStringLiteral("upgradeNode"));
    upgrade_->setText(tr("Upgrade"));
    upgrade_->setDiameter(22);
    upgrade_->setRadius(8.0);
    upgrade_->setPadding(10);
    upgrade_->setFontSize(11);
    upgrade_->setFontWeight(700);
    upgrade_->setFill(theme::actionFill(theme::yellow()), theme::actionFill(theme::yellow()));
    upgrade_->setTextColor(theme::actionText(theme::ink()), theme::actionText(theme::ink()));
    upgrade_->hide();
    connect(upgrade_, &QAbstractButton::clicked, this, [this] { upgrade(); });
    titleRow->addWidget(upgrade_);
    // Presets beside it for a Simulate node: one click to the core's settings (simulatePresets).
    presets_ = new RoundButton(this);
    presets_->setObjectName(QStringLiteral("simulatePresets"));
    presets_->setText(tr("Presets"));
    presets_->setDiameter(22);
    presets_->setRadius(8.0);
    presets_->setPadding(10);
    presets_->setFontSize(11);
    presets_->setToolTip(tr("Set this node's motion settings to a preset (bend, twist, damping, drag, root stiffness and "
                            "its profile, inertia, iterations); gravity, wind, collisions and water stay as they are"));
    presets_->hide();
    connect(presets_, &QAbstractButton::clicked, this, [this] { showPresets(); });
    titleRow->addWidget(presets_);
    designer_ = new RoundButton(this);
    designer_->setObjectName(QStringLiteral("featherDesignerOpen"));
    designer_->setText(tr("Designer"));
    designer_->setDiameter(22);
    designer_->setRadius(8.0);
    designer_->setPadding(10);
    designer_->setFontSize(11);
    designer_->setToolTip(tr("Draw this node's feather designs in the Feather Designer"));
    designer_->hide();
    connect(designer_, &QAbstractButton::clicked, this, [this] { emit featherDesignerRequested(node_); });
    titleRow->addWidget(designer_);
    layout->addLayout(titleRow);
    // The node's actions (buildActions): right under its title, outside the rows' scroll area.
    actions_ = new QWidget(this);
    actions_->setObjectName(QStringLiteral("nodeActions"));
    actionsGrid_ = new QGridLayout(actions_);
    actionsGrid_->setContentsMargins(0, 0, 0, 0);
    actionsGrid_->setHorizontalSpacing(6);
    actionsGrid_->setVerticalSpacing(4);
    actions_->hide();
    layout->addWidget(actions_);
    // The node's error from the last evaluation, red under its title (the graph's badge says it too).
    error_ = new QLabel(this);
    error_->setObjectName(QStringLiteral("nodeError"));
    error_->setWordWrap(true);
    error_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    error_->setStyleSheet(QStringLiteral("color: %1; font-weight: 600;").arg(theme::errorText().name()));
    error_->hide();
    layout->addWidget(error_);
    // The operator's description (what Maya's Attribute Editor shows under the node's name).
    description_ = new QLabel(this);
    description_->setWordWrap(true);
    description_->setStyleSheet(QStringLiteral("color: %1;").arg(theme::textMuted().name()));
    description_->hide();
    layout->addWidget(description_);
    note_ = new QLabel(this);
    note_->setObjectName(QStringLiteral("nodeNote"));
    note_->setWordWrap(true);
    note_->setStyleSheet(QStringLiteral("color: %1;").arg(theme::graphNote().name()));
    note_->hide();
    layout->addWidget(note_);
    bypass_ = new QCheckBox(tr("Bypass"), this);
    bypass_->setObjectName(QStringLiteral("nodeBypass"));
    bypass_->setEnabled(false);
    bypass_->hide();
    layout->addWidget(switchRow(this, bypass_));  // (a field row, as Properties': it shows and hides with the box)
    // When the node runs: always, in the viewport only (exports skip it), in renders only.
    evaluation_ = new QComboBox(this);
    evaluation_->setObjectName(QStringLiteral("nodeEvaluation"));
    evaluation_->addItem(tr("Always"), QStringLiteral("always"));
    evaluation_->addItem(tr("Viewport Only"), QStringLiteral("viewportOnly"));
    evaluation_->addItem(tr("Render Only"), QStringLiteral("renderOnly"));
    evaluation_->setToolTip(tr("Viewport Only: exports and renders skip the node (a fast stand-in). Render Only: the "
                               "viewport skips it (a heavy node kept for the final strands)."));
    evaluation_->hide();
    {
        auto* label = new QLabel(tr("Evaluate"));
        label->setToolTip(evaluation_->toolTip());
        layout->addWidget(fieldRow(this, label, evaluation_));  // (a field row: it shows and hides with the combo)
    }
    emptyIcon_ = emptyIcon(QStringLiteral("graph"), this);
    layout->addWidget(emptyIcon_, 0, Qt::AlignHCenter);
    empty_ = new QLabel(tr("Select a node in the graph to edit it."), this);
    empty_->setWordWrap(true);
    empty_->setAlignment(Qt::AlignHCenter);
    empty_->setStyleSheet(QStringLiteral("color: %1;").arg(theme::textMuted().name()));
    layout->addWidget(empty_);
    scroll_ = new QScrollArea(this);
    scroll_->setWidgetResizable(true);
    dragScroll(scroll_);  // Alt + middle drag scrolls it (issue #160)
    scroll_->setFrameShape(QFrame::NoFrame);
    scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);  // the rows take the panel's width
    scroll_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    formHost_ = new QWidget(scroll_);
    // The rows never widen the panel: a wide editor takes the width the panel has.
    formHost_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    list_ = new QVBoxLayout(formHost_);
    list_->setContentsMargins(0, 0, 8, 0);  // room before the scroll bar for the sliders' numbers
    list_->setSpacing(8);
    scroll_->setWidget(formHost_);
    layout->addWidget(scroll_, 1);
    addScrollFade(scroll_);
    connect(bypass_, &QCheckBox::toggled, this, [this](bool on) {
        if (updating_ || !document_ || node_.empty()) return;
        const std::string error = document_->setBypass(node_, on);
        if (!error.empty()) {
            emit message(QString::fromStdString(error));
            refresh();
            return;
        }
        emit edited();
    });
    connect(evaluation_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
        if (updating_ || !document_ || node_.empty() || index < 0) return;
        const std::string error = document_->setEvaluation(node_, evaluation_->itemData(index).toString().toStdString());
        if (!error.empty()) {
            emit message(QString::fromStdString(error));
            refresh();
            return;
        }
        emit edited();
    });
}

void ParamPanel::setDocument(GroomDocument* document) {
    document_ = document;
    node_.clear();
    build();
}

void ParamPanel::showNode(const std::string& node) {
    node_ = node;
    build();
}

void ParamPanel::refreshNote() {
    std::string text, error;
    if (document_ && !node_.empty()) {
        for (const auto& [name, why] : document_->nodeErrors()) {
            if (name == node_) error = why;
        }
        for (const auto& [name, note] : document_->nodeNotes()) {  // an attribute read that does not reach it too
            if (name == node_) text = note;
        }
        // A Scatter's or Resample's strand resolution: which Resample sets it (each branch its own).
        const nlohmann::json graph = nlohmann::json::parse(document_->graphJson(), nullptr, false);
        bool resamples = false;
        if (graph.is_object() && graph.contains("nodes") && graph["nodes"].is_array()) {
            for (const nlohmann::json& n : graph["nodes"]) {
                const std::string type = n.value("type", std::string());
                resamples = resamples || (n.value("name", std::string()) == node_ && (type == "Scatter" || type == "Resample"));
            }
        }
        if (resamples) {
            try {
                const GraphDocument doc = loadGraphJson(document_->graphJson());
                const std::string resolution = doc.graph.strandResolutionNote(doc.node(node_));
                if (!resolution.empty()) text += (text.empty() ? "" : "\nⓘ ") + resolution;
            } catch (const std::exception&) {
            }
        }
    }
    note_->setText(text.empty() ? QString() : QStringLiteral("\u24d8 ") + QString::fromStdString(text));
    note_->setVisible(!text.empty());
    error_->setText(error.empty() ? QString() : QStringLiteral("⚠ ") + QString::fromStdString(error));
    error_->setToolTip(QString::fromStdString(error));
    error_->setVisible(!error.empty());
    fitWrappedLabels();
}

void ParamPanel::fitWrappedLabels() {
    // The wrapped lines under the title keep every line: the rows' scroll area gives way, not them.
    const int w = width() >= 212 && width() <= 432 ? width() - 12 : 300;  // (not laid out yet: the Node panel's)
    for (QLabel* label : {description_, note_, error_}) {
        label->setMinimumHeight(label->isHidden() || label->text().isEmpty() ? 0 : label->heightForWidth(w));
    }
}

void ParamPanel::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    fitWrappedLabels();
}

QString ParamPanel::note() const { return note_->isVisible() ? note_->text() : QString(); }

QString ParamPanel::error() const { return error_->isHidden() ? QString() : error_->text(); }

void ParamPanel::clearForm() {
    while (QLayoutItem* item = list_->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    rows_.clear();
    sections_.clear();
    sectionButtons_.clear();  // (deleted with the list's widgets)
    labelSources_.clear();
    layerPanel_ = nullptr;  // (deleted with the list's widgets)
    layerList_ = nullptr;
    layerButtons_.clear();
    layerCount_ = 0;
}

QWidget* ParamPanel::attributeEditor(Row& row, const json& p, const json& value, const json& channels) {
    const bool writes = p.value("channel", std::string()) == "writes";
    const std::string name = row.name;
    const std::string current = value.is_string() ? value.get<std::string>() : std::string();
    auto* host = new QWidget(formHost_);
    auto* v = new QVBoxLayout(host);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(2);
    auto* h = new QHBoxLayout();
    h->setContentsMargins(0, 0, 0, 0);
    h->setSpacing(6);
    auto* chip = new QLabel(writes ? tr("Writes") : tr("Reads"), host);
    chip->setObjectName(QStringLiteral("attributeUse"));
    const QColor chipFill = writes ? theme::graphWrites() : theme::graphReads();
    chip->setStyleSheet(QStringLiteral("QLabel { background: %1; color: %2; border-radius: 6px; padding: 1px 6px; font-weight: 700; }")
                            .arg(chipFill.name(), theme::readableOn(chipFill).name()));
    chip->setToolTip(writes ? tr("Writes the attribute named here: a value per strand that nodes after it read by name. A name a node "
                                 "upstream writes is overwritten from here on.")
                            : tr("Reads the attribute named here, written by a node upstream (the list shows those reaching this node "
                                 "and which node writes each). A name that does not reach this node is ignored."));
    h->addWidget(chip);
    if (writes) {
        auto* line = new QLineEdit(host);
        line->setObjectName(QStringLiteral("attributeName"));
        line->setText(QString::fromStdString(current));
        line->setPlaceholderText(tr("none (no attribute)"));
        connect(line, &QLineEdit::editingFinished, this, [this, name, line, current] {
            const std::string text = line->text().trimmed().toStdString();
            if (text == current) return;
            edit(name, text, true);
            refresh();  // the warning as it is now
        });
        row.editors = {line};
        h->addWidget(line, 1);
    } else {
        auto* combo = new QComboBox(host);
        combo->setObjectName(QStringLiteral("attributeName"));
        combo->setEditable(true);
        combo->setInsertPolicy(QComboBox::NoInsert);
        for (const json& c : channels.value("incoming", json::array())) {
            const std::string channel = c.value("name", std::string()), node = c.value("node", std::string());
            combo->addItem(QString::fromStdString(node.empty() ? channel : channel + " (from " + node + ")"), QString::fromStdString(channel));
        }
        combo->setCurrentIndex(-1);
        combo->setEditText(QString::fromStdString(current));
        combo->lineEdit()->setPlaceholderText(tr("none"));
        combo->setToolTip(tr("Attributes reaching this node, each with the node that writes it last; type any other name"));
        auto commit = [this, name, current](const std::string& text) {
            if (text == current) return;
            edit(name, text, true);
            refresh();
        };
        connect(combo, QOverload<int>::of(&QComboBox::activated), this, [combo, commit](int index) {
            const QString channel = combo->itemData(index).toString();
            combo->setEditText(channel);
            commit(channel.toStdString());
        });
        connect(combo->lineEdit(), &QLineEdit::editingFinished, this, [combo, commit] {
            QString text = combo->currentText().trimmed();
            const int at = combo->findText(text);
            if (at >= 0) text = combo->itemData(at).toString();
            commit(text.toStdString());
        });
        row.editors = {combo};
        h->addWidget(combo, 1);
    }
    v->addLayout(h);
    QString note;
    QString color = theme::graphNote().name();
    if (writes) {
        QString over;
        for (const json& o : channels.value("overwrites", json::array())) {
            if (o.value("param", std::string()) != name) continue;
            over += QString(over.isEmpty() ? "" : ", ") + QString::fromStdString(o.value("name", std::string()) + " from " + o.value("node", std::string()));
        }
        if (!over.isEmpty()) {
            note = QStringLiteral("\u26a0 overwrites ") + over;
            color = theme::graphWarning().name();
        }
    } else {
        for (const json& r : channels.value("reads", json::array())) {
            if (r.value("param", std::string()) != name || r.value("reaches", false) || r.value("quiet", false)) continue;
            note = QStringLiteral("\u24d8 no node upstream writes ") + QString::fromStdString(r.value("name", std::string())) +
                   (r.value("optional", false) ? tr(": none applies") : tr(": this node ignores it"));
        }
    }
    if (!note.isEmpty()) {
        auto* label = new QLabel(note, host);
        label->setObjectName(QStringLiteral("attributeNote"));
        label->setWordWrap(true);
        label->setStyleSheet(QStringLiteral("color: %1;").arg(color));
        if (writes) {
            label->setToolTip(tr("A node upstream already writes this attribute: from here on the strands carry this node's, so nodes "
                                 "after it read this one. Give each node its own name (chained Clumps: lockId, then clumpId) unless "
                                 "replacing it is what you want."));
        }
        v->addWidget(label);
        row.attributeNote = label;
    }
    row.editor = writes ? "attributeWrites" : "attributeReads";
    return host;
}

QWidget* ParamPanel::numberEditor(Row& row, const json& p, const json& value, const QString& caption) {
    // One fill field with the caption and the number inside (the number edited inline, a value
    // typed past the span widening it): the span fits the default, the value may go anywhere.
    const std::string name = row.name;
    const bool integer = row.kind == "int";
    auto* slider = new ValueSlider(formHost_);
    slider->setCaption(caption);
    slider->setFill(integer ? theme::purple() : theme::blue());
    // Shown in the spec's unit: a fraction as a percentage (the slider holds the value x 100, the
    // document the value), the others with their suffix.
    // A unit that holds only while another param has some value (unitWhen: Noise's frequency in
    // world space) shows only then.
    const json unitWhen = p.value("unitWhen", json());
    const bool unitHolds = unitWhen.is_null() || conditionHolds(unitWhen, document_->paramOrDefault(node_, unitWhen.value("param", std::string())));
    row.unit = unitHolds ? p.value("unit", std::string()) : std::string();
    row.unitWhen = unitWhen;
    // A rate over time (unitPerTime: Simulate's gravity, a length per second squared): its unit,
    // then what follows it (980 cm/s²).
    DisplayUnit unit = displayUnit(row.unit, integer, p.value("decimals", -1));
    if (const json* nodeSpec = document_ ? document_->nodeSpec(node_) : nullptr) {
        const std::string key = nodeSpec->value("type", std::string()) + "." + name;
        for (const json& c : ui::Definitions::shipped().choices("unitPerTime")) {
            if (c.value("value", std::string()) != key) continue;
            unit.suffix = (unit.suffix.isEmpty() ? QStringLiteral(" units") : unit.suffix) + QString::fromStdString(c.value("label", std::string()));
        }
    }
    const double f = unit.factor;
    row.factor = f;
    const double defaultValue = (p.value("default", json(0.0)).is_number() ? p["default"].get<double>() : 0.0) * f;
    // The spec's slider range (softMin, softMax) when it has one, else one that fits the default; the
    // spec's hard limits (min, max: the core clamps there) bound what may be typed.
    auto range = sliderRange(defaultValue);
    if (p.contains("softMin") && p.contains("softMax")) range = {p["softMin"].get<double>() * f, p["softMax"].get<double>() * f};
    const double lowest = p.contains("min") ? p["min"].get<double>() * f : (integer ? -1000000000.0 : -1e9);
    const double highest = p.contains("max") ? p["max"].get<double>() * f : (integer ? 1000000000.0 : 1e9);
    slider->setRange(range.first, range.second);
    if (integer) {
        slider->setInteger(true);
        slider->setLimits(lowest, highest);
    } else {
        slider->setDecimals(unit.decimals);
        slider->setStep(std::max(0.001, (range.second - range.first) / 200.0));
        slider->setLimits(lowest, highest);
    }
    // The number with the spec's decimals, trailing zeros dropped (0.35, not 0.350), then the unit.
    const QString suffix = unit.suffix;
    const int decimals = unit.decimals;
    slider->setFormat([suffix, decimals, integer](double v) {
        return (integer ? QString::number(std::lround(v)) : trimmedNumber(v, decimals)) + suffix;
    });
    slider->setValue(value.is_number() ? value.get<double>() * f : defaultValue);
    // A drag previews every step and records one edit from where it started when the mouse
    // goes up; a typed value or a wheel step comes as a press, a change and a release at once.
    connect(slider, &ValueSlider::pressed, this, [this, name] {
        sliderDown_ = true;
        if (document_ && !node_.empty()) dragStart_ = document_->paramOrDefault(node_, name);
        emit dragging(true);
    });
    connect(slider, &ValueSlider::valueChanged, this, [this, name, integer, f](double v) {
        if (updating_) return;
        if (integer) edit(name, static_cast<std::int64_t>(std::lround(v)), false);
        else edit(name, v / f, false);
    });
    connect(slider, &ValueSlider::released, this, [this, name] {
        sliderDown_ = false;
        emit dragging(false);
        if (!document_ || node_.empty()) return;
        const json now = document_->paramOrDefault(node_, name);
        if (now != dragStart_) document_->recordEdit(node_, name, dragStart_, now);
        emit edited();
    });
    row.editors = {slider};
    return slider;
}

void ParamPanel::build() {
    updating_ = true;
    clearForm();
    note_->hide();  // shown again for a node with one
    error_->hide();
    const json* spec = document_ && !node_.empty() ? document_->nodeSpec(node_) : nullptr;
    title_->setVisible(spec != nullptr);
    description_->setVisible(spec != nullptr);
    bypass_->setVisible(false);  // Bypass is the node header's toggle (the graph), not a row here
    evaluation_->setVisible(spec != nullptr);
    empty_->setVisible(spec == nullptr);
    emptyIcon_->setVisible(spec == nullptr && !theme::glassy());
    scroll_->setVisible(spec != nullptr);
    upgrade_->hide();
    presets_->hide();
    designer_->hide();
    type_.clear();
    buildActions();
    if (!spec) {
        title_->setText(node_.empty() ? tr("No node") : QString::fromStdString(node_));
        bypass_->setEnabled(false);
        bypass_->setChecked(false);
        updating_ = false;
        updateGeometry();
        return;
    }
    // The type by its label ("Linked Groom" for a Reference node), as every host shows it.
    // A node from the node library by its own label ("Soft Frizz").
    const std::string kind = spec->contains("library") ? spec->value("label", std::string()) : nodeLabel(spec->value("type", std::string()));
    // A node named after its type ("collide", a Collide) by its type alone; a renamed one by its
    // name, the type after it.
    QString plainName = QString::fromStdString(node_), plainKind = QString::fromStdString(kind);
    plainName.remove(QRegularExpression(QStringLiteral("[\\s_\\d]"))), plainKind.remove(QLatin1Char(' '));
    title_->setText(plainName.compare(plainKind, Qt::CaseInsensitive) == 0 ? QString::fromStdString(kind)
                                                                           : QString::fromStdString(node_ + "  (" + kind + ")"));
    const auto [saved, newest] = document_->nodeVersion(node_);
    if (saved < newest) {
        // Saved with an older behaviour of its operator: Upgrade gives it the newest.
        const QString opType = QString::fromStdString(nodeLabel(spec->value("type", std::string())));
        upgrade_->setToolTip(tr("This %1 keeps the behaviour of version %2, as it was saved; %1 nodes are at version %3 now.\n"
                                "Upgrade: it evaluates as new %1 nodes do (its result may change). One undo step.")
                                 .arg(opType)
                                 .arg(saved)
                                 .arg(newest));
        upgrade_->show();
    }
    presets_->setVisible(spec->value("type", std::string()) == "Simulate");
    {
        // On a Grow Feathers node, and on a Feather Design node wired into one (the designer there,
        // the design picked).
        const std::vector<std::string> designs = document_->featherDesignsNodes();
        const bool grows = std::find(designs.begin(), designs.end(), node_) != designs.end() || !document_->featherDesignGrower(node_).empty();
        designer_->setVisible(grows && document_->scope().empty());
    }
    description_->setText(QString::fromStdString(spec->value("description", std::string())));
    description_->setVisible(!description_->text().isEmpty());
    refreshNote();
    bypass_->setEnabled(true);
    for (const GroomDocument::NodeInfo& info : document_->nodes()) {
        if (info.name != node_) continue;
        bypass_->setChecked(info.bypass);
        const int at = evaluation_->findData(QString::fromStdString(info.evaluation));
        evaluation_->setCurrentIndex(at < 0 ? 0 : at);
    }
    // What the map sources offer: the groom's painted maps and the scalp's other color sets.
    MapSourceEditor::Choices choices;
    for (const PaintedMap& m : document_->maps()) choices.maps.push_back({m.name, m.kind, m.texture, m.channels});
    choices.colorSets = document_->colorSetNames();

    const std::string type = spec->value("type", std::string());
    type_ = type;
    // A layer stack: its layers in a layer panel (buildLayerPanel), not under Layer k headers.
    if (type == "Layers" || type == "ColorLayers") {
        const json count = document_->paramOrDefault(node_, "layers");
        layerCount_ = std::clamp(count.is_number() ? static_cast<int>(std::lround(count.get<double>())) : 2, 1, 8);
    }
    std::map<std::string, std::pair<QLabel*, QBoxLayout*>> labelLines;  // a layer's value row: its name and its line
    // The sections (the core's, every host's: paramSections): headers only with two groups or more;
    // every advanced param in Advanced.
    const std::vector<std::string> sections = paramSections(spec->value("params", json::array()));
    std::size_t paramIndex = 0;
    // The attributes reaching the node, written and read (graphChannels), for the attribute params.
    const json allChannels = document_->channels();
    const json nodeChannels = allChannels.value(node_, json::object());
    for (const json& p : spec->value("params", json::array())) {
        const std::string section = paramIndex < sections.size() ? sections[paramIndex] : std::string();
        ++paramIndex;
        Row row;
        row.name = p.value("name", std::string());
        row.kind = p.value("kind", std::string());
        // A param a later version of the operator added: the node does nothing with it until it is upgraded.
        if (!groomlab::paramInVersion(p, std::get<0>(document_->nodeVersion(node_)))) continue;
        // A Compound's definition is its inner graph, not a value to edit: its exposed params are the rows.
        if ((type == "Compound" || type == "Script") && row.name == "definition") continue;
        if (p.value("stored", false)) continue;  // data a tool keeps (Scales' placed scales), never a row
        if (layerCount_ > 0) {
            if (row.name == "layers") continue;  // the layer panel's + and - set it
            row.layer = layerOfParam(row.name, &row.layerPart);
            if (row.layer > layerCount_) continue;  // not in the stack
        }
        row.section = section;
        row.showWhen = p.value("showWhen", json());
        row.rowOf = p.value("row", std::string());
        const bool exposed = document_->paramExposed(node_, row.name);
        // What it is called: the spec's label ("Object(s)"), else its name as words; a ◆ when it is
        // exposed as an input (as Maya's Attribute Editor marks it).
        // One labelled by an item of a list another param names (labelFrom: Scales' share of each
        // prototype, by its name): the core's paramListLabel, every host's.
        QString labelText = p.contains("label") ? QString::fromStdString(p.value("label", std::string())) : prettyName(row.name);
        if (p.contains("labelFrom") && p["labelFrom"].is_object()) {
            const std::string source = p["labelFrom"].value("param", std::string());
            labelSources_.insert(source);
            const std::string listed = paramListLabel(p, document_->paramOrDefault(node_, source));
            if (!listed.empty()) labelText = QString::fromStdString(listed);
        }
        const QString shownName = labelText + (exposed ? QStringLiteral(" ◆") : QString());
        const json value = document_->paramOrDefault(node_, row.name);
        const QString description = QString::fromStdString(p.value("description", std::string()));
        const bool mappable = p.value("mappable", false);
        const std::string fedBy = document_->paramInputSource(node_, row.name);
        QWidget* field = nullptr;
        const std::string name = row.name;
        if (row.kind == "bool") {
            auto* box = new QCheckBox(formHost_);
            box->setChecked(value.is_boolean() && value.get<bool>());
            connect(box, &QCheckBox::toggled, this, [this, name](bool on) { edit(name, on, true); });
            row.editors = {box};
            row.editor = "bool";
            field = box;
        } else if ((row.kind == "int" || row.kind == "float") && mappable) {
            // The value's editor inside the source editor: shown while the source is a value
            // (the row's label names the param, so the slider carries the number alone).
            QWidget* constant = numberEditor(row, p, value.is_number() ? value : p.value("default", json(0.0)), QString());
            auto* map = new MapSourceEditor(constant, formHost_);
            map->setChoices(choices);
            map->setValue(value, exposed, fedBy);
            connect(map, &MapSourceEditor::mapEdited, this, [this, name, map] {
                if (updating_) return;
                edit(name, map->value(), true);
            });
            connect(map, &MapSourceEditor::sourceChanged, this, [this, name, map](MapSourceEditor::Source source) {
                if (updating_ || source != MapSourceEditor::Source::Constant) return;
                // Back to a number: the value's editor shows; what it holds is the value now.
                for (const Row& r : rows_) {
                    if (r.name == name) edit(name, valueOf(r), true);
                }
            });
            connect(map, &MapSourceEditor::portRequested, this, [this, name](bool on) {
                if (updating_ || !document_ || node_.empty()) return;
                const std::string error = document_->exposeParam(node_, name, on);
                if (!error.empty()) {
                    emit message(QString::fromStdString(error));
                    refresh();
                    return;
                }
                emit edited();
            });
            row.map = map;
            row.editor = "map";
            field = map;
        } else if (row.kind == "int" && p.value("field", false)) {
            // A plain number box, no slider (a UDIM: one picked, not dragged through).
            auto* box = new QSpinBox(formHost_);
            box->setRange(p.contains("min") ? p["min"].get<int>() : -1000000000, p.contains("max") ? p["max"].get<int>() : 1000000000);
            box->setValue(value.is_number() ? static_cast<int>(std::lround(value.get<double>())) : 0);
            box->setKeyboardTracking(false);
            connect(box, QOverload<int>::of(&QSpinBox::valueChanged), this,
                    [this, name](int v) { edit(name, static_cast<std::int64_t>(v), true); });
            row.editors = {box};
            row.editor = "field";
            field = box;
        } else if (row.kind == "int" || row.kind == "float") {
            field = numberEditor(row, p, value, shownName);
            row.editor = row.kind;
        } else if (row.kind == "string" && p.value("meshAttribute", false)) {
            // An attribute of the nodes upstream to order a To Mesh's UDIMs by: the core's list
            // (meshUvAttributesJson, every host's), each as "Node: Param"; none, or another typed.
            auto* combo = new QComboBox(formHost_);
            combo->addItem(tr("(none)"), QString());
            json found = json::array();
            try {
                found = json::parse(meshUvAttributesJson(document_->graph().dump(), node_));
            } catch (const std::exception&) {
            }
            for (const json& a : found) {
                combo->addItem(QString::fromStdString(a.value("label", std::string())), QString::fromStdString(a.value("key", std::string())));
            }
            const QString current = QString::fromStdString(value.is_string() ? value.get<std::string>() : std::string());
            if (combo->findData(current) < 0) combo->addItem(current, current);
            combo->setCurrentIndex(std::max(0, combo->findData(current)));
            connect(combo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                    [this, name, combo](int i) { edit(name, combo->itemData(i).toString().toStdString(), true); });
            row.editors = {combo};
            row.editor = "enum";
            field = combo;
        } else if (row.kind == "string" && (p.value("channel", std::string()) == "writes" || p.value("channel", std::string()) == "reads")) {
            field = attributeEditor(row, p, value, nodeChannels);
        } else if (row.kind == "string") {
            const json choicesList = p.value("choices", json::array());
            const bool objects = name == "prototype" && (type == "Instance" || type == "Scales");
            if (choicesList.is_array() && !choicesList.empty()) {
                // Each value shown by the spec's words for it (choiceLabels), else as it is.
                const json labels = p.value("choiceLabels", json::array());
                auto* combo = new QComboBox(formHost_);
                for (std::size_t k = 0; k < choicesList.size(); ++k) {
                    const QString v = QString::fromStdString(choicesList[k].get<std::string>());
                    combo->addItem(k < labels.size() && labels[k].is_string() ? QString::fromStdString(labels[k].get<std::string>()) : v, v);
                }
                const QString current = QString::fromStdString(value.is_string() ? value.get<std::string>() : std::string());
                if (combo->findData(current) < 0) combo->addItem(current, current);
                combo->setCurrentIndex(std::max(0, combo->findData(current)));
                connect(combo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                        [this, name, combo](int i) { edit(name, combo->itemData(i).toString().toStdString(), true); });
                row.editors = {combo};
                row.editor = "enum";
                field = combo;
            } else if (objects) {
                // Object(s): one mesh picked from the groom's (and the built-in ones), or several
                // ticked in the + menu, separated by commas (variants, one per instance).
                std::vector<std::string> meshes;
                for (const auto& entry : document_->file().prototypes) meshes.push_back(entry.first);
                for (const std::string& b : builtinPrototypeNames()) {
                    if (std::find(meshes.begin(), meshes.end(), b) == meshes.end()) meshes.push_back(b);
                }
                auto* host = new QWidget(formHost_);
                auto* h = new QHBoxLayout(host);
                h->setContentsMargins(0, 0, 0, 0);
                h->setSpacing(4);
                auto* combo = new QComboBox(host);
                combo->setEditable(true);
                combo->setInsertPolicy(QComboBox::NoInsert);
                for (const std::string& m : meshes) combo->addItem(QString::fromStdString(m));
                combo->setCurrentText(QString::fromStdString(value.is_string() ? value.get<std::string>() : std::string()));
                connect(combo, QOverload<int>::of(&QComboBox::activated), this, [this, name, combo](int i) {
                    // (one mesh: the core's text for it, quoted where its name holds a space)
                    const std::string text = instancePrototypeText({combo->itemText(i).toStdString()});
                    combo->setCurrentText(QString::fromStdString(text));
                    edit(name, text, true);
                });
                connect(combo->lineEdit(), &QLineEdit::editingFinished, this,
                        [this, name, combo] { edit(name, combo->currentText().trimmed().toStdString(), true); });
                h->addWidget(combo, 1);
                auto* pick = new QToolButton(host);
                pick->setObjectName(QStringLiteral("objectsPick"));
                pick->setText(QStringLiteral("+"));
                pick->setToolTip(tr("Tick several meshes: they are listed separated by commas (variants, one per instance)"));
                pick->setPopupMode(QToolButton::InstantPopup);
                pick->setStyleSheet(QStringLiteral("QToolButton { border: 1px solid %1; border-radius: 4px; padding: 1px 8px; }")
                                        .arg(theme::textDim().name()));
                auto* menu = new QMenu(pick);
                const std::vector<std::string> current = instancePrototypeNames(combo->currentText().toStdString());
                for (const std::string& m : meshes) {
                    QAction* a = menu->addAction(QString::fromStdString(m));
                    a->setCheckable(true);
                    a->setChecked(std::find(current.begin(), current.end(), m) != current.end());
                    connect(a, &QAction::toggled, this, [this, name, combo, m](bool on) {
                        // (the core's list rule: instances.h)
                        const std::string text = instancePrototypeToggled(combo->currentText().toStdString(), m, on);
                        combo->setCurrentText(QString::fromStdString(text));
                        edit(name, text, true);
                    });
                }
                if (meshes.empty()) menu->addAction(tr("(no meshes in the groom yet)"))->setEnabled(false);
                pick->setMenu(menu);
                h->addWidget(pick);
                row.editors = {combo};
                row.editor = "string";
                field = host;
            } else {
                auto* line = new QLineEdit(formHost_);
                line->setText(QString::fromStdString(value.is_string() ? value.get<std::string>() : std::string()));
                connect(line, &QLineEdit::editingFinished, this, [this, name, line] { edit(name, line->text().toStdString(), true); });
                row.editors = {line};
                row.editor = "string";
                field = line;
            }
        } else if (row.kind == "vec3" && p.value("unit", std::string()) == "color") {
            auto* color = new ColorEditor(formHost_);
            if (value.is_array() && value.size() == 3 && value[0].is_number() && value[1].is_number() && value[2].is_number()) {
                color->setLinear({value[0].get<float>(), value[1].get<float>(), value[2].get<float>()});
            }
            connect(color, &ColorEditor::edited, this, [this, name, color](bool live) {
                if (updating_) return;
                const auto rgb = color->linear();
                const json v = json::array({rgb[0], rgb[1], rgb[2]});
                // The picker's live colors are one edit, from the color before the first.
                if (live && !dragLive_) {
                    dragStart_ = document_ ? document_->paramOrDefault(node_, name) : json();
                    dragLive_ = true;
                }
                edit(name, v, !live && !dragLive_);
                if (!live && dragLive_) {
                    dragLive_ = false;
                    if (document_ && !node_.empty()) document_->recordEdit(node_, name, dragStart_, document_->paramOrDefault(node_, name));
                }
            });
            row.color = color;
            row.editor = "color";
            field = color;
            if (p.value("colorField", false) && type == "ColorLayers") {
                // A layer's color: a value, or a map it holds itself (as a number's: painted, a
                // texture, a color set, an expression, or a port), the map's r g b coloring it.
                auto* map = new MapSourceEditor(color, formHost_);
                map->setChoices(choices);
                map->setValue(value, exposed, fedBy);
                connect(map, &MapSourceEditor::mapEdited, this, [this, name, map] {
                    if (updating_) return;
                    edit(name, map->value(), true);
                });
                connect(map, &MapSourceEditor::sourceChanged, this, [this, name, color](MapSourceEditor::Source source) {
                    if (updating_ || source != MapSourceEditor::Source::Constant) return;
                    const auto rgb = color->linear();  // back to a color: the one the editor holds
                    edit(name, json::array({rgb[0], rgb[1], rgb[2]}), true);
                });
                connect(map, &MapSourceEditor::portRequested, this, [this, name](bool on) {
                    if (updating_ || !document_ || node_.empty()) return;
                    const std::string error = document_->exposeParam(node_, name, on);
                    if (!error.empty()) {
                        emit message(QString::fromStdString(error));
                        refresh();
                        return;
                    }
                    emit edited();
                });
                row.map = map;
                row.editor = "map";
                field = map;
            } else if (p.value("colorField", false)) {
                // A color a Map node's rgb output can drive: a port for it on the node (the color
                // here then multiplies the map's).
                auto* host = new QWidget(formHost_);
                auto* column = new QVBoxLayout(host);
                column->setContentsMargins(0, 0, 0, 0);
                column->setSpacing(4);
                color->setParent(host);
                column->addWidget(color);
                auto* portRow = new QHBoxLayout();
                portRow->setContentsMargins(0, 0, 0, 0);
                auto* port = new QCheckBox(tr("Map port"), host);
                port->setObjectName(QStringLiteral("colorPort_") + QString::fromStdString(name));
                port->setChecked(exposed);
                port->setToolTip(tr("Expose the color as an input on the node, for a Map node's rgb output to color "
                                    "each strand (times this color)"));
                portRow->addWidget(port);
                auto* fed = new QLabel(fedBy.empty() ? QString() : tr("× %1").arg(QString::fromStdString(fedBy)), host);
                fed->setStyleSheet(QStringLiteral("color: %1;").arg(theme::textDim().name()));
                portRow->addWidget(fed, 1);
                column->addLayout(portRow);
                connect(port, &QCheckBox::toggled, this, [this, name](bool on) {
                    if (updating_ || !document_ || node_.empty()) return;
                    const std::string error = document_->exposeParam(node_, name, on);
                    if (!error.empty()) {
                        emit message(QString::fromStdString(error));
                        refresh();
                        return;
                    }
                    emit edited();
                });
                field = host;
            }
        } else if (row.kind == "vec3") {
            auto* host = new QWidget(formHost_);
            auto* h = new QHBoxLayout(host);
            h->setContentsMargins(0, 0, 0, 0);
            // The spec's decimals (the catalog's, as every host shows them), trailing zeros dropped.
            const int decimals = p.value("decimals", 3);
            for (int k = 0; k < 3; ++k) {
                auto* spin = new TrimmedSpinBox(host);
                spin->setRange(-1e9, 1e9);
                spin->setDecimals(std::max(0, decimals));
                spin->setSingleStep(0.01);
                spin->setKeyboardTracking(false);
                spin->setMinimumWidth(56);
                spin->setValue(value.is_array() && value.size() == 3 && value[k].is_number() ? value[k].get<double>() : 0.0);
                h->addWidget(spin);
                row.editors.push_back(spin);
            }
            for (QWidget* w : row.editors) {
                connect(static_cast<QDoubleSpinBox*>(w), &QDoubleSpinBox::valueChanged, this, [this, name] {
                    if (updating_) return;
                    for (const Row& r : rows_) {
                        if (r.name == name) edit(name, valueOf(r), true);
                    }
                });
            }
            row.editor = "vec3";
            field = host;
        } else if (row.kind == "ramp") {
            auto* host = new QWidget(formHost_);
            auto* v = new QVBoxLayout(host);
            v->setContentsMargins(0, 0, 0, 0);
            v->setSpacing(4);
            auto* ramp = new RampEditor(host);
            ramp->setValue(value);
            v->addWidget(ramp);
            // A Curve port the graph wires (a Curve node's ramp replaces this one while fed).
            auto* portRow = new QHBoxLayout();
            portRow->setContentsMargins(0, 0, 0, 0);
            auto* port = new QCheckBox(tr("Curve port"), host);
            port->setChecked(exposed);
            port->setToolTip(tr("Expose the ramp as a Curve input on the node, for a Curve node to feed"));
            portRow->addWidget(port);
            auto* fed = new QLabel(fedBy.empty() ? QString() : tr("fed by %1").arg(QString::fromStdString(fedBy)), host);
            fed->setStyleSheet(QStringLiteral("color: %1;").arg(theme::textDim().name()));
            portRow->addWidget(fed, 1);
            v->addLayout(portRow);
            connect(port, &QCheckBox::toggled, this, [this, name](bool on) {
                if (updating_ || !document_ || node_.empty()) return;
                const std::string error = document_->exposeParam(node_, name, on);
                if (!error.empty()) {
                    emit message(QString::fromStdString(error));
                    refresh();
                    return;
                }
                emit edited();
            });
            connect(ramp, &RampEditor::edited, this, [this, name, ramp](bool live) {
                if (updating_) return;
                if (live && !dragLive_) {
                    dragStart_ = document_ ? document_->paramOrDefault(node_, name) : json();
                    dragLive_ = true;
                }
                edit(name, ramp->value(), !live && !dragLive_);
                if (!live && dragLive_) {
                    dragLive_ = false;
                    if (document_ && !node_.empty()) document_->recordEdit(node_, name, dragStart_, document_->paramOrDefault(node_, name));
                }
            });
            row.ramp = ramp;
            row.editor = "ramp";
            field = host;
        } else {
            // A map param (a Map node's own): the JSON as it is.
            auto* label = new QLabel(shortJson(value), formHost_);
            label->setToolTip(QString::fromStdString(value.dump(2)));
            row.editors = {label};
            row.editor = "label";
            field = label;
        }
        const std::string channelUse = p.value("channel", std::string());
        field->setToolTip(channelUse == "writes" ? tr("Writes an attribute (a value per strand, read by name downstream).\n") + description
                          : channelUse == "reads" ? tr("Reads an attribute written upstream.\n") + description
                                                  : description);
        auto* rowHost = new QWidget(formHost_);
        auto* label = new QLabel(shownName, rowHost);
        label->setToolTip(description);
        label->setStyleSheet(QStringLiteral("color: %1; font-weight: 600;").arg(theme::textDim().name()));
        field->setParent(rowHost);
        if (row.editor == "int" || row.editor == "float") {
            // The slider carries its own caption: the whole width, no label beside it.
            delete label;
            auto* v = new QVBoxLayout(rowHost);
            v->setContentsMargins(0, 0, 0, 0);
            v->addWidget(field);
        } else if (row.editor == "ramp" || row.editor == "color" || row.editor == "map") {
            // A wide editor under its name, the panel's whole width.
            auto* v = new QVBoxLayout(rowHost);
            v->setContentsMargins(0, 0, 0, 0);
            v->setSpacing(4);
            if (row.editor == "map") {
                // Paint this param (Maya's right-click > Paint, in one click): a vertex map named
                // after the node and param, wired here, the Paint brush on it.
                auto* top = new QHBoxLayout();
                top->setContentsMargins(0, 0, 0, 0);
                top->addWidget(label, 1);
                if (row.layer > 0 && row.layerPart.empty()) labelLines[name] = {label, top};
                auto* paint = new RoundButton(rowHost);
                paint->setObjectName(QStringLiteral("paintParam_") + QString::fromStdString(name));
                // A paintbrush (every host's: Maya's chip, Blender's brush icon).
                paint->setIcon(QStringLiteral(":/groomlab/icons/groomLab_paint.svg"), 16);
                paint->setAccessibleName(tr("Paint"));
                paint->setDiameter(24);
                paint->setFill(theme::actionFill(theme::yellow()), theme::actionFill(theme::yellow()));
                paint->setIconColor(theme::actionText(theme::ink()), theme::actionText(theme::ink()));
                paint->setToolTip(tr("Paint this param: a vertex map named after the node and param (white = its value now, black = 0) "
                                     "feeds it, and the Paint brush paints it: strokes lower it, Ctrl raises it (one undo step)"));
                connect(paint, &QAbstractButton::clicked, this, [this, name] {
                    if (!document_ || node_.empty()) return;
                    emit paintParamRequested(node_, name);
                });
                top->addWidget(paint);
                v->addLayout(top);
            } else {
                v->addWidget(label);
            }
            v->addWidget(field);
        } else {
            auto* h = new QHBoxLayout(rowHost);
            h->setContentsMargins(0, 0, 0, 0);
            h->setSpacing(8);
            label->setFixedWidth(108);
            h->addWidget(label);
            h->addWidget(field, 1);
        }
        // Any other param takes a Value port (one value for the whole node: a Value node, or an
        // Expression set to give a value): right-click the row to expose it; while one feeds it,
        // the row says so and its editor rests.
        // A param that takes an input port (Maya's linkable): its right-click menu, the host's
        // (graph_ui.json's paramMenu: Expose as Input, Paint, Drive with Slider), else Expose alone.
        if (p.contains("port") && p["port"].is_object()) {
            rowHost->setProperty("glParam", QString::fromStdString(name));
            rowHost->setContextMenuPolicy(Qt::CustomContextMenu);
            connect(rowHost, &QWidget::customContextMenuRequested, this, [this, name, rowHost](const QPoint& at) {
                if (!document_ || node_.empty()) return;
                QMenu menu(this);
                fillParamMenu(&menu, name);
                if (!menu.isEmpty()) menu.exec(rowHost->mapToGlobal(at));
            });
        }
        if (p.contains("port") && p["port"].value("type", std::string()) == "Value") {
            rowHost->setObjectName(QStringLiteral("paramRow_") + QString::fromStdString(name));
            if (exposed && !fedBy.empty()) {
                field->setEnabled(false);
                // Driven: the field in the theme's driven color (Maya's driven attribute), resting.
                if (auto* s = qobject_cast<ValueSlider*>(field)) {
                    const QColor driven = theme::uiColor("driven");
                    s->setStateColor(driven.isValid() ? driven : theme::graphDriven());
                }
                auto* fed = new QLabel(tr("← set by %1").arg(QString::fromStdString(fedBy)), rowHost);
                fed->setObjectName(QStringLiteral("paramFed_") + QString::fromStdString(name));
                fed->setStyleSheet(QStringLiteral("color: %1;").arg(theme::textDim().name()));
                rowHost->layout()->addWidget(fed);
            } else if (exposed) {
                field->setToolTip(field->toolTip() + tr("\nExposed as an input: a Value node linked to it sets it"));
            }
        }
        row.host = rowHost;
        rows_.push_back(std::move(row));
    }
    // The rows by section: the main params, each group under its header, Advanced, then the groups
    // marked groupLast (the core's paramSectionOrder, every host's).
    const std::vector<std::string> order = paramSectionOrder(spec->value("params", json::array()));
    for (const std::string& section : order) {
        if (!section.empty() && layerCount_ > 0 && !layerPanel_) buildLayerPanel(labelLines);  // after the main params
        if (std::none_of(rows_.begin(), rows_.end(), [&](const Row& r) { return r.section == section && r.layer == 0; })) continue;
        Section s;
        s.name = section;
        if (!section.empty()) {
            auto* header = new QPushButton(formHost_);
            header->setObjectName(QStringLiteral("paramSection_") + QString::fromStdString(section));
            header->setCheckable(true);
            header->setFlat(true);
            header->setCursor(Qt::PointingHandCursor);
            // The design's caps header: small muted capitals after a chevron, a hairline above. Its
            // line's height as its least (min-height 0 let a form laid out at its least height, one
            // without wrapped text, squeeze the headers to a sliver).
            header->setStyleSheet(QStringLiteral(
                "QPushButton { background: transparent; border: none; border-top: 1px solid %3; border-radius: 0; color: %1; "
                "font-size: 11px; font-weight: 600; text-align: left; padding: 6px 0 2px 0; min-height: 14px; } "
                "QPushButton:hover { color: %2; }")
                                      .arg(theme::textMuted().name(), theme::textDim().name(), theme::divider().name()));
            header->setChecked(!folded(section));
            titleSection(header, section);
            connect(header, &QAbstractButton::toggled, this, [this, section](bool open) { setFolded(section, !open); });
            list_->addWidget(header);
            s.header = header;
        }
        for (const Row& r : rows_) {
            if (r.section != section || r.layer > 0) continue;
            // A param on another's row (its spec's "row": a falloff beside its mode): after that
            // one's field, when both are in this section.
            const auto partner = std::find_if(rows_.begin(), rows_.end(),
                                              [&](const Row& o) { return !r.rowOf.empty() && o.name == r.rowOf && o.section == section; });
            if (partner != rows_.end() && partner->host) {
                if (auto* line = qobject_cast<QBoxLayout*>(partner->host->layout())) {
                    r.host->setParent(partner->host);
                    line->addWidget(r.host, 1);
                    continue;
                }
            }
            list_->addWidget(r.host);
        }
        // The node's actions for this section (graph_ui.json's "section"): at its end.
        if (QWidget* actions = sectionActions(section)) {
            list_->addWidget(actions);
            s.actions = actions;
        }
        sections_.push_back(s);
    }
    if (layerCount_ > 0 && !layerPanel_) buildLayerPanel(labelLines);
    list_->addStretch(1);
    sectionActionsShown_ = sectionActionsKey();
    updateVisibility();
    updating_ = false;
    updateGeometry();
}

void ParamPanel::titleSection(QAbstractButton* header, const std::string& name) const {
    setSectionHeader(header, QString::fromStdString(name), header->isChecked());
}

bool ParamPanel::folded(const std::string& section) const {
    if (section.empty()) return false;
    const auto it = foldedSections().find({type_, section});
    return it != foldedSections().end() ? it->second : section == kAdvanced;
}

void ParamPanel::setFolded(const std::string& section, bool on) {
    if (section.empty() || type_.empty()) return;
    foldedSections()[{type_, section}] = on;
    for (const Section& s : sections_) {
        if (s.name != section || !s.header) continue;
        const QSignalBlocker block(s.header);
        s.header->setChecked(!on);
        titleSection(s.header, section);
    }
    updateVisibility();
}

void ParamPanel::updateVisibility() {
    if (!document_ || node_.empty()) return;
    // A unit that follows another param (Noise's frequency by its space) changed: built again.
    for (const Row& r : rows_) {
        if (r.unitWhen.is_null()) continue;
        if (conditionHolds(r.unitWhen, document_->paramOrDefault(node_, r.unitWhen.value("param", std::string()))) == r.unit.empty()) {
            refresh();
            return;
        }
    }
    // A row's showWhen holds, and the row of the param it names shows too, and so on up (Clump's
    // count hides with clumpBy).
    // (the core's paramShown, every host's)
    const json* spec = document_->nodeSpec(node_);
    const json params = spec ? spec->value("params", json::array()) : json::array();
    auto shownByCondition = [&](const Row& row) {
        return paramShown(params, row.name, [&](const std::string& on) { return document_->paramOrDefault(node_, on); });
    };
    for (const Section& s : sections_) {
        const bool open = !folded(s.name);
        bool anyShown = false;
        for (const Row& r : rows_) {
            if (r.section != s.name || r.layer > 0) continue;
            const bool shown = shownByCondition(r);
            anyShown = anyShown || shown;
            r.host->setVisible(shown && open);
        }
        if (s.header) s.header->setVisible(anyShown);
        if (s.actions) s.actions->setVisible(anyShown && open);
    }
    updateLayerPanel();
    updateGeometry();
}

void ParamPanel::buildLayerPanel(const std::map<std::string, std::pair<QLabel*, QBoxLayout*>>& labelLines) {
    // A paint program's layer panel: the selected layer's Mode and Opacity, the stack top first
    // (each line its eye, its name, its value), then + - up down. The rows are the built ones.
    layerPanel_ = new QWidget(formHost_);
    layerPanel_->setObjectName(QStringLiteral("layerPanel"));
    auto* v = new QVBoxLayout(layerPanel_);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(6);
    auto* header = new QWidget(layerPanel_);
    header->setObjectName(QStringLiteral("layerHeader"));
    auto* headerLines = new QVBoxLayout(header);
    headerLines->setContentsMargins(0, 0, 0, 0);
    headerLines->setSpacing(8);
    for (Row& r : rows_) {
        if (r.layer == 0 || (r.layerPart != "Mode" && r.layerPart != "Opacity")) continue;
        r.host->setParent(header);
        headerLines->addWidget(r.host);  // (one layer's shown: updateLayerPanel)
    }
    v->addWidget(header);
    auto* list = new QWidget(layerPanel_);
    list->setObjectName(QStringLiteral("layerList"));
    layerList_ = new QVBoxLayout(list);
    layerList_->setContentsMargins(0, 0, 0, 0);
    layerList_->setSpacing(4);
    auto rowOf = [this](int k, const char* part) -> Row* {
        for (Row& r : rows_) {
            if (r.layer == k && r.layerPart == part) return &r;
        }
        return nullptr;
    };
    for (int k = layerCount_; k >= 1; --k) {
        auto* item = new QFrame(list);
        item->setObjectName(QStringLiteral("layerItem_%1").arg(k));
        auto* lines = new QVBoxLayout(item);
        lines->setContentsMargins(6, 4, 6, 6);
        lines->setSpacing(4);
        auto* name = new QToolButton(item);
        name->setObjectName(QStringLiteral("layerName_%1").arg(k));
        name->setText(tr("Layer %1").arg(k));
        name->setAutoRaise(true);
        name->setCursor(Qt::PointingHandCursor);
        name->setToolTip(tr("Select layer %1: its Mode and Opacity show above the stack; + - and the arrows act on it").arg(k));
        connect(name, &QToolButton::clicked, this, [this, k] { selectLayer(k); });
        Row* on = rowOf(k, "On");
        Row* value = rowOf(k, "");
        auto* eye = on && !on->editors.empty() ? qobject_cast<QCheckBox*>(on->editors[0]) : nullptr;
        if (eye) {
            // The On box as an eye (open: on), its box hidden.
            eye->setStyleSheet(QStringLiteral("QCheckBox { spacing: 0px; } QCheckBox::indicator { width: 0px; height: 0px; border: none; }"));
            eye->setCursor(Qt::PointingHandCursor);
            eye->setToolTip(tr("Use layer %1 (off: left out of the stack, its settings kept)").arg(k));
            auto showEye = [eye](bool shown) {
                eye->setIcon(QIcon(tintedIcon(shown ? QStringLiteral(":/groomlab/icons/ui_eye.svg") : QStringLiteral(":/groomlab/icons/ui_eye_off.svg"),
                                              shown ? theme::textDim() : theme::textMuted(), 16, eye->devicePixelRatioF())));
            };
            showEye(eye->isChecked());
            connect(eye, &QCheckBox::toggled, eye, showEye);
        }
        const auto line = value ? labelLines.find(value->name) : labelLines.end();
        if (line != labelLines.end()) {
            // The value row's own line: the eye and the name in place of its label (its Paint button stays).
            auto [label, top] = line->second;
            delete top->replaceWidget(label, name);
            top->setStretchFactor(name, 1);
            delete label;
            if (eye) top->insertWidget(0, eye);
        } else {
            auto* h = new QHBoxLayout();
            h->setContentsMargins(0, 0, 0, 0);
            if (eye) h->addWidget(eye);
            h->addWidget(name, 1);
            lines->addLayout(h);
        }
        if (value) {
            value->host->setParent(item);
            lines->addWidget(value->host);
        }
        if (on) {
            delete on->host;  // (its label; the eye moved)
            on->host = item;
        }
        layerList_->addWidget(item);
    }
    v->addWidget(list);
    auto* buttons = new QHBoxLayout();
    buttons->setContentsMargins(0, 0, 0, 0);
    buttons->setSpacing(4);
    auto button = [&](const std::string& id, const char* icon, const QString& name, const QString& tip) {
        auto* b = new QToolButton(layerPanel_);
        b->setObjectName(QStringLiteral("layer_") + QString::fromStdString(id));
        b->setIcon(QIcon(tintedIcon(QString::fromLatin1(icon), theme::textDim(), 16, devicePixelRatioF())));
        b->setAccessibleName(name);
        b->setToolTip(tip);
        b->setStyleSheet(QStringLiteral("QToolButton { border: 1px solid %1; border-radius: 4px; padding: 2px 8px; }").arg(theme::divider().name()));
        connect(b, &QToolButton::clicked, this, [this, id] { layerEdit(id); });
        buttons->addWidget(b);
        layerButtons_[id] = b;
    };
    button("add", ":/groomlab/icons/ui_plus.svg", tr("Add Layer"), tr("A new layer above the selected one: normal, clear (opacity 0), on (one undo step)"));
    button("remove", ":/groomlab/icons/ui_glyph_delete.svg", tr("Remove Layer"),
           tr("Remove the selected layer, its maps and links with it; the layers above move down (one undo step)"));
    buttons->addStretch(1);
    button("up", ":/groomlab/icons/ui_glyph_up.svg", tr("Move Up"), tr("Move the selected layer up the stack, over the one above it (one undo step)"));
    button("down", ":/groomlab/icons/ui_glyph_down.svg", tr("Move Down"), tr("Move the selected layer down the stack, under the one below it (one undo step)"));
    v->addLayout(buttons);
    list_->addWidget(layerPanel_);
}

void ParamPanel::updateLayerPanel() {
    if (!layerPanel_) return;
    const int selected = selectedLayer();
    for (const Row& r : rows_) {
        if (r.layer > 0 && (r.layerPart == "Mode" || r.layerPart == "Opacity")) r.host->setVisible(r.layer == selected);
    }
    for (int k = 1; k <= layerCount_; ++k) {
        const bool on = k == selected;
        auto* item = layerPanel_->findChild<QFrame*>(QStringLiteral("layerItem_%1").arg(k));
        if (!item || item->property("glSelected") == QVariant(on)) continue;  // (an edit's: restyled only when it changes)
        item->setProperty("glSelected", on);
        item->setStyleSheet(QStringLiteral("QFrame#layerItem_%1 { background: %2; border: 1px solid %3; border-radius: 6px; }")
                                .arg(k)
                                .arg(on ? theme::accentSoft().name(QColor::HexArgb) : QStringLiteral("transparent"),
                                     on ? theme::accentEdge().name(QColor::HexArgb) : theme::divider().name(QColor::HexArgb)));
        if (auto* name = layerPanel_->findChild<QToolButton*>(QStringLiteral("layerName_%1").arg(k))) {
            name->setStyleSheet(QStringLiteral("QToolButton { color: %1; font-weight: %2; text-align: left; border: none; }")
                                    .arg((on ? theme::accentInk() : theme::textDim()).name())
                                    .arg(on ? 700 : 600));
        }
    }
    auto enable = [this](const char* id, bool on) {
        const auto it = layerButtons_.find(id);
        if (it != layerButtons_.end()) it->second->setEnabled(on);
    };
    enable("add", layerCount_ < 8);
    enable("remove", layerCount_ > 1);
    enable("up", selected < layerCount_);
    enable("down", selected > 1);
}

int ParamPanel::selectedLayer() const {
    if (layerCount_ <= 0) return 0;
    const auto it = selectedLayers_.find(node_);
    return std::clamp(it == selectedLayers_.end() ? layerCount_ : it->second, 1, layerCount_);
}

void ParamPanel::selectLayer(int k) {
    if (layerCount_ <= 0) return;
    selectedLayers_[node_] = std::clamp(k, 1, layerCount_);
    updateLayerPanel();
    updateGeometry();
}

std::vector<int> ParamPanel::layerOrder() const {
    std::vector<int> out;
    if (!layerList_) return out;
    for (int i = 0; i < layerList_->count(); ++i) {
        const QWidget* item = layerList_->itemAt(i)->widget();
        const QString name = item ? item->objectName() : QString();
        if (name.startsWith(QStringLiteral("layerItem_"))) out.push_back(name.mid(10).toInt());
    }
    return out;
}

QAbstractButton* ParamPanel::layerButton(const std::string& id) const {
    const auto it = layerButtons_.find(id);
    return it != layerButtons_.end() ? it->second : nullptr;
}

void ParamPanel::layerEdit(const std::string& what) {
    if (!document_ || node_.empty() || layerCount_ <= 0) return;
    const int k = selectedLayer();
    int selected = k;
    std::string error;
    if (what == "add") {
        error = document_->addLayer(node_, k, &selected);
    } else if (what == "remove") {
        error = document_->removeLayer(node_, k);
        selected = std::max(1, k - 1);  // the one under it, as a paint program's
    } else if (what == "up" || what == "down") {
        selected = what == "up" ? k + 1 : k - 1;
        error = document_->moveLayer(node_, k, selected);
    }
    if (!error.empty()) {
        emit message(QString::fromStdString(error));
        return;
    }
    selectedLayers_[node_] = selected;
    // Not under the button's own click: the panel is built again on the next turn of the loop.
    refresh();
    emit edited();
}

const ParamPanel::Row* ParamPanel::rowNamed(const std::string& name) const {
    for (const Row& r : rows_) {
        if (r.name == name) return &r;
    }
    return nullptr;
}

bool ParamPanel::rowShown(const std::string& name) const {
    const Row* r = rowNamed(name);
    return r && r->host && r->host->isVisibleTo(const_cast<ParamPanel*>(this));
}

std::string ParamPanel::sectionOf(const std::string& name) const {
    const Row* r = rowNamed(name);
    return r ? r->section : std::string();
}

ValueSlider* ParamPanel::numberSlider(const std::string& name) const {
    for (const Row& r : rows_) {
        if (r.name == name && (r.kind == "float" || r.kind == "int") && !r.editors.empty()) return qobject_cast<ValueSlider*>(r.editors[0]);
    }
    return nullptr;
}

void ParamPanel::fillParamMenu(QMenu* menu, const std::string& name) {
    if (!document_ || node_.empty()) return;
    if (paramMenuFiller_) {
        paramMenuFiller_(menu, node_, name);
        return;
    }
    QAction* expose = menu->addAction(tr("Expose as Input"));
    expose->setCheckable(true);
    expose->setChecked(document_->paramExposed(node_, name));
    expose->setToolTip(tr("A port on the node for a Value node (or an Expression set to give a value) to set this param for the whole node"));
    connect(expose, &QAction::triggered, this, [this, name](bool on) {
        const std::string error = document_->exposeParam(node_, name, on);
        if (!error.empty()) emit message(QString::fromStdString(error));
        // Not under the menu's own click: the panel is built again on the next turn of the loop.
        QTimer::singleShot(0, this, [this] {
            refresh();
            emit edited();
        });
    });
}

void ParamPanel::upgrade() {
    if (!document_ || node_.empty()) return;
    const std::string error = document_->upgradeNode(node_);
    if (!error.empty()) {
        emit message(QString::fromStdString(error));
        return;
    }
    // Not under the button's own click: the panel is built again on the next turn of the loop.
    refresh();
    emit edited();
}

void ParamPanel::showPresets() {
    if (!document_ || node_.empty()) return;
    QMenu menu(this);
    menu.setToolTipsVisible(true);
    for (const SimPreset& preset : simulatePresets()) {
        QAction* action = menu.addAction(QString::fromStdString(preset.title));
        action->setToolTip(QString::fromStdString(preset.description));
        action->setData(QString::fromStdString(preset.name));
    }
    QAction* picked = menu.exec(presets_->mapToGlobal(QPoint(0, presets_->height())));
    if (!picked) return;
    const std::string error = document_->applySimulatePreset(node_, picked->data().toString().toStdString());
    if (!error.empty()) {
        emit message(QString::fromStdString(error));
        return;
    }
    emit message(tr("%1: %2 settings").arg(QString::fromStdString(node_), picked->text()));
    // Not under the menu's own click: the panel is built again on the next turn of the loop.
    refresh();
    emit edited();
}

void ParamPanel::refreshActions() {
    QTimer::singleShot(0, this, [this] { buildActions(); });
}

void ParamPanel::buildActions() {
    for (auto& [id, b] : actionButtons_) {
        actionsGrid_->removeWidget(b);
        b->hide();
        b->deleteLater();  // (one may be the button whose click got here)
    }
    actionButtons_.clear();
    const bool shown = document_ && !node_.empty() && document_->nodeSpec(node_) && nodeActionsFiller_;
    if (shown) {
        for (const NodeAction& a : nodeActionsFiller_(node_)) {
            if (!a.section.empty()) continue;  // (in its section: sectionActions)
            auto* b = new QPushButton(a.label, actions_);
            b->setObjectName(QStringLiteral("nodeAction_") + QString::fromStdString(a.id));
            b->setToolTip(a.tip);
            b->setEnabled(a.enabled);
            // After the click is over: the action may rebuild this panel (and this button).
            connect(b, &QPushButton::clicked, this, [run = a.run] {
                if (run) QTimer::singleShot(0, run);
            });
            const int at = static_cast<int>(actionButtons_.size());
            actionsGrid_->addWidget(b, at / 2, at % 2);
            actionButtons_.emplace_back(a.id, b);
        }
    }
    actions_->setVisible(!actionButtons_.empty());
}

QWidget* ParamPanel::sectionActions(const std::string& section) {
    if (section.empty() || !nodeActionsFiller_ || !document_ || node_.empty()) return nullptr;
    QWidget* box = nullptr;
    QHBoxLayout* line = nullptr;
    for (const NodeAction& a : nodeActionsFiller_(node_)) {
        if (a.section != section) continue;
        if (!box) {
            box = new QWidget(formHost_);
            box->setObjectName(QStringLiteral("sectionActions_") + QString::fromStdString(section).remove(QLatin1Char(' ')));
            line = new QHBoxLayout(box);
            line->setContentsMargins(0, 2, 0, 2);
            line->setSpacing(6);
        }
        auto* b = new QPushButton(a.label, box);
        b->setObjectName(QStringLiteral("nodeAction_") + QString::fromStdString(a.id));
        b->setToolTip(a.tip);
        b->setEnabled(a.enabled);
        b->setCheckable(a.checkable);
        b->setChecked(a.checked);
        // After the click is over: the action may rebuild this panel (and this button).
        connect(b, &QPushButton::clicked, this, [this, run = a.run] {
            if (run) QTimer::singleShot(0, this, [this, run] {
                run();
                refresh();  // (its state: Place Scales on, Clear Placed Scales enabled)
            });
        });
        line->addWidget(b);
        sectionButtons_.emplace_back(a.id, b);
    }
    if (line) line->addStretch(1);
    return box;
}

std::string ParamPanel::sectionActionsKey() const {
    std::string key;
    if (!nodeActionsFiller_ || !document_ || node_.empty()) return key;
    for (const NodeAction& a : nodeActionsFiller_(node_)) {
        if (a.section.empty()) continue;
        key += a.section + "/" + a.id + (a.enabled ? "+" : "-") + (a.checked ? "*" : "") + ";";
    }
    return key;
}

std::vector<std::string> ParamPanel::actionIds() const {
    std::vector<std::string> ids;
    for (const auto& [id, b] : actionButtons_) ids.push_back(id);
    return ids;
}

QPushButton* ParamPanel::actionButton(const std::string& id) const {
    for (const auto& [i, b] : actionButtons_) {
        if (i == id) return b;
    }
    for (const auto& [i, b] : sectionButtons_) {
        if (i == id) return b;
    }
    return nullptr;
}

QSize ParamPanel::sizeHint() const {
    // As tall as the rows (the host sizes the floating panel to this, within the view; the rows
    // scroll past that): the title, the description and the bypass box over the form.
    int height = 12;
    // (Bypass and Evaluate: their field rows, as tall as a row.)
    for (QWidget* w : {static_cast<QWidget*>(title_), static_cast<QWidget*>(actions_), bypass_->parentWidget(), evaluation_->parentWidget(),
                       static_cast<QWidget*>(emptyIcon_), static_cast<QWidget*>(empty_)}) {
        if (w->isVisibleTo(const_cast<ParamPanel*>(this))) height += std::max(w->sizeHint().height(), w->minimumHeight()) + 6;
    }
    // The wrapped lines (the error, the description, the note) at the panel's width, every line.
    const int w = width() >= 212 && width() <= 432 ? width() - 12 : 300;  // (not laid out yet: the Node panel's)
    for (QLabel* label : {error_, description_, note_}) {
        if (label->isVisibleTo(const_cast<ParamPanel*>(this)) && !label->text().isEmpty()) height += label->heightForWidth(w) + 6;
    }
    if (scroll_->isVisibleTo(const_cast<ParamPanel*>(this))) height += formHost_->sizeHint().height() + 6;
    return QSize(300, height);
}

json ParamPanel::valueOf(const Row& row) const {
    if (row.ramp) return row.ramp->value();
    if (row.map && row.map->source() != MapSourceEditor::Source::Constant) return row.map->value();
    if (row.color) {
        const auto rgb = row.color->linear();
        return json::array({rgb[0], rgb[1], rgb[2]});
    }
    if (row.map && row.map->source() != MapSourceEditor::Source::Constant) return row.map->value();
    if (row.kind == "bool") return static_cast<QCheckBox*>(row.editors[0])->isChecked();
    if (row.kind == "int") return static_cast<std::int64_t>(std::lround(static_cast<ValueSlider*>(row.editors[0])->value()));
    if (row.kind == "float") return static_cast<ValueSlider*>(row.editors[0])->value() / row.factor;
    if (row.kind == "vec3") {
        json v = json::array();
        for (QWidget* w : row.editors) v.push_back(static_cast<QDoubleSpinBox*>(w)->value());
        return v;
    }
    if (row.kind == "string") {
        if (auto* combo = qobject_cast<QComboBox*>(row.editors[0])) {
            const QVariant data = combo->currentData();  // a choice: its value (the text is its label)
            return (data.isValid() && !combo->isEditable() ? data.toString() : combo->currentText()).toStdString();
        }
        return static_cast<QLineEdit*>(row.editors[0])->text().toStdString();
    }
    return nullptr;
}

json ParamPanel::shownValue(const std::string& name) const {
    const Row* r = rowNamed(name);
    return r ? valueOf(*r) : json(nullptr);
}

QString ParamPanel::description() const { return description_->isVisibleTo(const_cast<ParamPanel*>(this)) ? description_->text() : QString(); }

std::string ParamPanel::editorKind(const std::string& name) const {
    const Row* r = rowNamed(name);
    return r ? r->editor : std::string();
}

QString ParamPanel::attributeNote(const std::string& name) const {
    const Row* r = rowNamed(name);
    return r && r->attributeNote ? r->attributeNote->text() : QString();
}

QStringList ParamPanel::attributeChoices(const std::string& name) const {
    QStringList out;
    for (const Row& r : rows_) {
        if (r.name != name || r.editor != "attributeReads") continue;
        auto* combo = static_cast<QComboBox*>(r.editors[0]);
        for (int i = 0; i < combo->count(); ++i) out << combo->itemText(i);
    }
    return out;
}

RampEditor* ParamPanel::rampEditor(const std::string& name) const {
    const Row* r = rowNamed(name);
    return r ? r->ramp : nullptr;
}

ColorEditor* ParamPanel::colorEditor(const std::string& name) const {
    const Row* r = rowNamed(name);
    return r ? r->color : nullptr;
}

MapSourceEditor* ParamPanel::mapEditor(const std::string& name) const {
    const Row* r = rowNamed(name);
    return r ? r->map : nullptr;
}

void ParamPanel::refresh() {
    if (!document_ || node_.empty()) return;
    // Rebuilding keeps the sliders' ranges right and the map choices current (the form is
    // small), but not under the editor that asked: a refresh comes through the host from an
    // editor's own signal (a spin box's valueChanged, a key's drag), and deleting that editor
    // inside its handler is a use after free. So the rebuild waits for the event loop, and
    // while a drag is live (its editor must stay to finish it) the drag's end brings it.
    if (dragLive_ || sliderDown_ || rebuildPending_) return;
    rebuildPending_ = true;
    QTimer::singleShot(0, this, [this] {
        rebuildPending_ = false;
        if (!dragLive_ && !sliderDown_) build();
    });
}

void ParamPanel::rebuildNow() {
    if (!document_ || node_.empty()) return;
    build();
}

void ParamPanel::edit(const std::string& name, const json& value, bool record) {
    if (updating_ || !document_ || node_.empty()) return;
    const std::string error = document_->setParam(node_, name, value, record);
    if (!error.empty()) {
        emit message(QString::fromStdString(error));
        refresh();
        return;
    }
    updateVisibility();  // rows shown only in some mode follow it at once
    // A row labelled by this param's list (labelFrom), or a section's actions it changes (UVs' Add
    // Attribute with the mode): the form again.
    if (labelSources_.count(name) || sectionActionsKey() != sectionActionsShown_) refresh();
    emit edited();
}

}  // namespace groomlab::app
