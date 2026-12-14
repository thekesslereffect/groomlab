// SPDX-License-Identifier: Apache-2.0
#include "find_command.h"

#include <algorithm>

#include <QEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QTimer>
#include <QVBoxLayout>

#include "groomlab/node_catalog.h"
#include "theme.h"

namespace groomlab::app {

namespace {

constexpr int kMaxShown = static_cast<int>(groomlab::kCommandsShown);
constexpr int kEntryRole = Qt::UserRole;

}  // namespace

FindCommand::FindCommand(std::vector<Entry> entries, QWidget* parent)
    : QFrame(parent, Qt::Popup | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint), entries_(std::move(entries)) {
    setAttribute(Qt::WA_DeleteOnClose);
    // A see-through window around a rounded card (a top-level window is square: its corners show
    // round only so); the card is the one styled.
    setAttribute(Qt::WA_TranslucentBackground, true);
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    auto* body = new QFrame(this);
    body->setObjectName(QStringLiteral("findCommand"));
    body->setAttribute(Qt::WA_StyledBackground, true);
    outer->addWidget(body);
    body->setStyleSheet(QStringLiteral("#findCommand { background: %1; border: 1px solid %2; border-radius: %3px; }")
                      .arg((theme::uiColor("field").isValid() ? theme::uiColor("field") : theme::card()).name(),
                           (theme::uiColor("popupEdge").isValid() ? theme::uiColor("popupEdge") : theme::divider()).name())
                      .arg(theme::cardRadius()));
    setFixedWidth(460);
    auto* column = new QVBoxLayout(body);
    column->setContentsMargins(8, 8, 8, 8);
    column->setSpacing(6);
    box_ = new QLineEdit(body);
    box_->setObjectName(QStringLiteral("findCommandBox"));
    box_->setPlaceholderText(tr("Find a command: alembic, comb, bake, preset..."));
    box_->setClearButtonEnabled(true);
    box_->installEventFilter(this);
    connect(box_, &QLineEdit::textChanged, this, &FindCommand::filter);
    column->addWidget(box_);
    list_ = new QListWidget(body);
    list_->setObjectName(QStringLiteral("findCommandList"));
    list_->setFrameShape(QFrame::NoFrame);
    list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list_->setUniformItemSizes(true);
    connect(list_, &QListWidget::itemActivated, this, [this](QListWidgetItem* item) { run(item); });
    connect(list_, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) { run(item); });
    column->addWidget(list_);
    foot_ = new QLabel(body);
    foot_->setStyleSheet(QStringLiteral("color: %1; font-size: 11px;").arg(theme::textMuted().name()));
    column->addWidget(foot_);
    filter({});
}

void FindCommand::filter(const QString& text) {
    list_->clear();
    // The core's ranking (node_catalog.h findCommandShown: Maya's too).
    std::vector<groomlab::CommandEntry> all;
    all.reserve(entries_.size());
    for (const Entry& e : entries_) all.push_back({e.label.toStdString(), e.detail.toStdString(), e.kind == tr("Brush")});
    for (const std::size_t i : groomlab::findCommandShown(text.toStdString(), all)) {
        const Entry& e = entries_[i];
        auto* item = new QListWidgetItem(QStringLiteral("%1    · %2").arg(e.label, e.kind), list_);
        item->setToolTip(e.detail);
        item->setData(kEntryRole, static_cast<int>(i));
    }
    if (list_->count() > 0) list_->setCurrentRow(0);
    const int rows = std::clamp(list_->count(), 1, kMaxShown);
    const int row = std::max({list_->sizeHintForRow(0), list_->fontMetrics().height() + 8, 22});
    list_->setFixedHeight(rows * row + 2 * list_->frameWidth() + 6);
    foot_->setText(text.trimmed().isEmpty() ? tr("%1 commands, brushes and presets · Enter runs · Esc closes").arg(entries_.size())
                                            : tr("%n found", "", list_->count()));
    adjustSize();
}

bool FindCommand::runCurrent() {
    QListWidgetItem* item = list_->currentItem();
    if (!item) return false;
    run(item);
    return true;
}

void FindCommand::run(QListWidgetItem* item) {
    if (!item) return;
    const int i = item->data(kEntryRole).toInt();
    if (i < 0 || i >= static_cast<int>(entries_.size())) return;
    const std::function<void()> fn = entries_[static_cast<std::size_t>(i)].run;
    close();
    // (After the popup is gone: a command may open a dialog of its own.)
    if (!fn) return;
    if (QWidget* host = parentWidget()) QTimer::singleShot(0, host, fn);
    else QTimer::singleShot(0, fn);
}

bool FindCommand::eventFilter(QObject* watched, QEvent* event) {
    if (watched == box_ && event->type() == QEvent::KeyPress) {
        const int key = static_cast<QKeyEvent*>(event)->key();
        if (key == Qt::Key_Down || key == Qt::Key_Up) {
            const int row = list_->currentRow() + (key == Qt::Key_Down ? 1 : -1);
            list_->setCurrentRow(std::clamp(row, 0, std::max(0, list_->count() - 1)));
            return true;
        }
        if (key == Qt::Key_Return || key == Qt::Key_Enter) {
            runCurrent();
            return true;
        }
        if (key == Qt::Key_Escape) {
            close();
            return true;
        }
    }
    return QFrame::eventFilter(watched, event);
}

void FindCommand::openOver(QWidget* window) {
    if (window) {
        const QPoint at = window->mapToGlobal(QPoint((window->width() - width()) / 2, 60));
        move(at);
    }
    show();
    box_->setFocus();
}

}  // namespace groomlab::app
