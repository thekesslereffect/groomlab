// SPDX-License-Identifier: Apache-2.0
#include "library_window.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <stdexcept>

#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QSlider>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include "card_parts.h"
#include "glass.h"
#include "groom_document.h"
#include "library_placing.h"
#include "list_bar.h"
#include "theme.h"

namespace groomlab::app {

QString libraryWords(const std::string& key, const ui::json& values) {
    const ui::json& library = ui::Definitions::shipped().get("lists/library");
    const ui::json& own = library.at("labels").at(ui::kHost);
    const ui::json& text = own.contains(key) ? own.at(key) : library.at(key);
    return QString::fromStdString(ui::fill(text.get<std::string>(), values));
}

namespace {

constexpr int kPathRole = Qt::UserRole + 1;
constexpr int kTagsShown = 10;
constexpr int kPictureCard = 88;  // the save card's picture, pixels
const QString kSizeKey = QStringLiteral("library/pictureSize");

QString qs(const std::string& s) { return QString::fromStdString(s); }

QString words(const std::string& key, const ui::json& values = ui::json::object()) { return libraryWords(key, values); }

QString actionText(const char* key, const std::string& id, const ui::json& values = ui::json::object()) {
    return qs(ui::fill(ui::hostText(key, ui::kHost, {&ui::Definitions::shipped().action(id)}), values));
}

std::string joined(const std::vector<std::string>& lines, const char* between = "; ") {
    std::string out;
    for (const std::string& l : lines) out += (out.empty() ? "" : between) + l;
    return out;
}

// What a picture lies on (its own background is clear): a soft light behind the hair, so dark hair
// reads on a dark theme.
QBrush backdrop(const QRectF& rect) {
    QRadialGradient glow(rect.center(), rect.width() * 0.75);
    glow.setColorAt(0.0, QColor(0x8A, 0x8E, 0x96));
    glow.setColorAt(1.0, QColor(0x3C, 0x3F, 0x46));
    return glow;
}

QLabel* textLine(const char* role, bool wrap, QWidget* parent) {
    auto* l = new QLabel(parent);
    l->setProperty("role", QString::fromLatin1(role));
    l->setWordWrap(wrap);
    return l;
}

// A picture drawn `size` wide: a small and a large one at the ends of the size slider say what it sets.
class PictureMark : public QWidget {
public:
    PictureMark(int size, QWidget* parent) : QWidget(parent) { setFixedSize(size, size); }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const double w = width(), h = height();
        painter.setPen(QPen(theme::textDim(), std::max(1.0, w / 12.0)));
        painter.drawRoundedRect(QRectF(1.0, 1.0, w - 2.0, h - 2.0), w * 0.15, w * 0.15);
        painter.drawPolyline(QPolygonF(QList<QPointF>{
            {0.15 * w, 0.78 * h}, {0.4 * w, 0.45 * h}, {0.58 * w, 0.66 * h}, {0.7 * w, 0.54 * h}, {0.85 * w, 0.78 * h}}));
    }
};

// A picture on a card, the name under it, a star on a favorite.
class AssetDelegate : public QStyledItemDelegate {
public:
    AssetDelegate(LibraryWindow* window, std::function<const GroomAsset*(const QString&)> asset)
        : QStyledItemDelegate(window), window_(window), asset_(std::move(asset)) {}

    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const override { return window_->pictureSize() + QSize(8, 30); }

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        const GroomAsset* asset = asset_(index.data(kPathRole).toString());
        if (!asset) return;
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setRenderHint(QPainter::SmoothPixmapTransform);
        const double side = window_->pictureSize().width();
        const QRectF card(option.rect.x() + 4, option.rect.y() + 4, side, side);
        const bool chosen = option.state.testFlag(QStyle::State_Selected), hover = option.state.testFlag(QStyle::State_MouseOver);
        QPainterPath shape;
        shape.addRoundedRect(card, 6, 6);
        const QPixmap picture = window_->picture(*asset);
        if (!picture.isNull()) {
            painter->fillPath(shape, backdrop(card));
            painter->setClipPath(shape);
            painter->drawPixmap(card, picture, QRectF(picture.rect()));
            painter->setClipping(false);
        } else {
            painter->fillPath(shape, theme::card());
            const int size = static_cast<int>(side * 0.4);
            const QPixmap blank = tintedIcon(asset->kind == "scalp" ? QStringLiteral(":/groomlab/icons/ui_layers.svg")
                                                                    : QStringLiteral(":/groomlab/icons/ui_logo.svg"),
                                             theme::textMuted(), size, painter->device()->devicePixelRatioF());
            painter->drawPixmap(QRectF(card.center().x() - size / 2.0, card.center().y() - size / 2.0, size, size), blank, QRectF(blank.rect()));
        }
        if (chosen || hover) {
            painter->setPen(QPen(chosen ? theme::blue() : theme::textMuted(), chosen ? 2 : 1));
            painter->drawPath(shape);
        }
        if (!window_->behind(asset->path).empty()) {  // saved again since a groom here took it
            const QString text = words("badge");
            const QRectF badge(card.x() + 5, card.y() + 5, option.fontMetrics.horizontalAdvance(text) + 14, option.fontMetrics.height() + 4);
            painter->setPen(Qt::NoPen);
            painter->setBrush(theme::uiColor("accentFill"));
            painter->drawRoundedRect(badge, badge.height() / 2, badge.height() / 2);
            painter->setPen(theme::uiColor("accentText"));
            painter->drawText(badge, Qt::AlignCenter, text);
            painter->setBrush(Qt::NoBrush);
        }
        if (asset->favorite) {
            painter->setPen(theme::blue());
            painter->drawText(card.adjusted(0, 3, -6, 0), Qt::AlignRight | Qt::AlignTop, QStringLiteral("★"));
        }
        painter->setPen(chosen ? theme::text() : theme::textDim());
        painter->drawText(QRectF(card.x(), card.bottom() + 2, side, 20), Qt::AlignHCenter | Qt::AlignVCenter,
                          option.fontMetrics.elidedText(qs(asset->name), Qt::ElideRight, static_cast<int>(side)));
        painter->restore();
    }

private:
    LibraryWindow* window_;
    std::function<const GroomAsset*(const QString&)> asset_;
};

QVBoxLayout* cardRows(QFrame* frame, const char* name) {
    frame->setObjectName(QLatin1String(name));
    frame->setProperty("role", "card");
    auto* rows = new QVBoxLayout(frame);
    rows->setContentsMargins(10, 10, 10, 10);
    rows->setSpacing(6);
    return rows;
}

QPushButton* button(const QString& text, const char* name, QWidget* parent, bool primary = false) {
    auto* b = new QPushButton(text, parent);
    b->setObjectName(QLatin1String(name));
    b->setAutoDefault(false);
    if (primary) b->setProperty("role", "primary");
    return b;
}

void openInFiles(const QString& folder) { QDesktopServices::openUrl(QUrl::fromLocalFile(folder)); }

QString folderLabel(const std::string& folder) {
    const QString name = QDir(qs(folder)).dirName();
    return name.isEmpty() ? qs(folder) : name;
}

}  // namespace

// ---- The save card -------------------------------------------------------------------------------
// What a save or a rename is made in: the picture, the name, the tags, the folder.

class LibraryWindow::SaveCard : public QFrame {
public:
    struct Asked {
        QString title, ok, name;
        std::vector<std::string> tags;
        QImage picture;
        std::vector<std::string> folders;
        QString others;  // the document's other grooms by name ("": no such choice)
        QString about;
        std::function<void(const GroomAssetInfo& info, const std::string& folder, bool others)> accept;
        std::function<QImage(bool others)> pictureWith;  // with or without them
    };

    explicit SaveCard(QWidget* parent) : QFrame(parent) {
        QVBoxLayout* rows = cardRows(this, "libraryCard");
        title_ = textLine("subheading", false, this);
        title_->setStyleSheet(QStringLiteral("padding-top: 0px;"));
        rows->addWidget(title_);
        auto* row = new QHBoxLayout();
        row->setSpacing(8);
        picture_ = new QLabel(this);
        picture_->setObjectName(QStringLiteral("libraryCardPicture"));
        picture_->setFixedSize(kPictureCard, kPictureCard);
        row->addWidget(picture_, 0, Qt::AlignTop);
        auto* fields = new QVBoxLayout();
        fields->setSpacing(6);
        name_ = new QLineEdit(this);
        name_->setObjectName(QStringLiteral("libraryName"));
        name_->setPlaceholderText(words("name"));
        fields->addWidget(name_);
        tags_ = new QLineEdit(this);
        tags_->setObjectName(QStringLiteral("libraryTags"));
        tags_->setPlaceholderText(words("tags"));
        fields->addWidget(tags_);
        folder_ = new QComboBox(this);
        folder_->setObjectName(QStringLiteral("libraryFolder"));
        folder_->setToolTip(words("folderTip"));
        fields->addWidget(folder_);
        others_ = new QCheckBox(this);
        others_->setObjectName(QStringLiteral("libraryOthers"));
        others_->setToolTip(words("withOthersTip"));
        fields->addWidget(others_);
        fields->addStretch(1);
        row->addLayout(fields, 1);
        rows->addLayout(row);
        about_ = textLine("hint", true, this);
        rows->addWidget(about_);
        auto* buttons = new QHBoxLayout();
        buttons->addStretch(1);
        auto* cancel = button(words("cancel"), "librarySaveCancel", this);
        ok_ = button(words("save"), "librarySave", this, true);
        buttons->addWidget(cancel);
        buttons->addWidget(ok_);
        rows->addLayout(buttons);
        connect(cancel, &QPushButton::clicked, this, [this] { closeCard(); });
        connect(ok_, &QPushButton::clicked, this, [this] { accept(); });
        connect(name_, &QLineEdit::returnPressed, this, [this] { accept(); });
        connect(tags_, &QLineEdit::returnPressed, this, [this] { accept(); });
        connect(name_, &QLineEdit::textChanged, this, [this](const QString& t) { ok_->setEnabled(!t.trimmed().isEmpty()); });
        connect(others_, &QCheckBox::toggled, this, [this](bool on) {
            if (!asked_.pictureWith) return;
            asked_.picture = asked_.pictureWith(on);
            showPicture(asked_.picture);
        });
        hide();
    }

    void open(Asked asked) {
        asked_ = {};  // (filling the fields changes nothing)
        title_->setText(asked.title);
        ok_->setText(asked.ok);
        name_->setText(asked.name);
        QStringList tags;
        for (const std::string& t : asked.tags) tags << qs(t);
        tags_->setText(tags.join(QStringLiteral(", ")));
        folder_->clear();
        for (const std::string& f : asked.folders) {
            folder_->addItem(folderLabel(f), qs(f));
            folder_->setItemData(folder_->count() - 1, qs(f), Qt::ToolTipRole);
        }
        folder_->setVisible(asked.folders.size() > 1);
        others_->setChecked(false);
        others_->setText(words("withOthers", {{"names", asked.others.toStdString()}}));
        others_->setVisible(!asked.others.isEmpty());
        about_->setText(asked.about);
        about_->setVisible(!asked.about.isEmpty());
        ok_->setEnabled(!asked.name.trimmed().isEmpty());
        asked_ = std::move(asked);
        showPicture(asked_.picture);
        show();
        name_->setFocus();
        name_->selectAll();
    }
    void closeCard() {
        asked_ = {};
        hide();
    }
    QImage picture() const { return asked_.picture; }

protected:
    void keyPressEvent(QKeyEvent* event) override {
        if (event->key() == Qt::Key_Escape) {
            closeCard();
            return;
        }
        QFrame::keyPressEvent(event);
    }

private:
    void accept() {
        if (!asked_.accept || name_->text().trimmed().isEmpty()) return;
        GroomAssetInfo info;
        info.name = name_->text().trimmed().toStdString();
        info.tags = parseGroomAssetTags(tags_->text().toStdString());
        const auto run = asked_.accept;  // (it closes the card)
        run(info, folder_->currentData().toString().toStdString(), others_->isChecked());
    }
    void showPicture(const QImage& image) {
        picture_->setVisible(!image.isNull());
        if (image.isNull()) return;
        const qreal ratio = devicePixelRatioF();
        QPixmap card(QSize(kPictureCard, kPictureCard) * ratio);
        card.setDevicePixelRatio(ratio);
        card.fill(Qt::transparent);
        // Filtered down to the card's size first: drawn at a sixth of its own it would skip pixels.
        const QImage small = image.scaled(card.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        QPainter painter(&card);
        painter.setRenderHint(QPainter::Antialiasing);
        const QRectF rect(0, 0, kPictureCard, kPictureCard);
        QPainterPath shape;
        shape.addRoundedRect(rect, 6, 6);
        painter.fillPath(shape, backdrop(rect));
        painter.setClipPath(shape);
        painter.drawImage(rect, small);
        painter.end();
        picture_->setPixmap(card);
    }

    Asked asked_;
    QLabel* title_ = nullptr;
    QLabel* picture_ = nullptr;
    QLineEdit* name_ = nullptr;
    QLineEdit* tags_ = nullptr;
    QComboBox* folder_ = nullptr;
    QCheckBox* others_ = nullptr;
    QLabel* about_ = nullptr;
    QPushButton* ok_ = nullptr;
};

// ---- The place card ------------------------------------------------------------------------------
// Shown while a groom is placed by hand: how to, its turn and size, Mirror, Done.

class LibraryWindow::PlaceCard : public QFrame {
public:
    PlaceCard(LibraryWindow* window, MainWindow* main) : QFrame(window), main_(main) {
        QVBoxLayout* rows = cardRows(this, "libraryPlaceCard");
        title_ = textLine("subheading", true, this);
        title_->setStyleSheet(QStringLiteral("padding-top: 0px;"));
        rows->addWidget(title_);
        hint_ = textLine("about", true, this);
        rows->addWidget(hint_);
        turn_ = slider("libraryPlaceTurn", "turn", "turnTip");
        turn_->setLimits(-180.0, 180.0);
        turn_->setRange(-180.0, 180.0);
        turn_->setStep(1.0);
        turn_->setFormat([](double v) { return QStringLiteral("%1°").arg(v, 0, 'f', 0); });
        rows->addWidget(turn_);
        size_ = slider("libraryPlaceSize", "size", "placeSizeTip");
        size_->setLimits(PatchPlacer::kMinSize, PatchPlacer::kMaxSize);
        size_->setRange(0.1, 3.0);
        size_->setStep(0.01);
        size_->setFormat([](double v) { return QStringLiteral("%1×").arg(v, 0, 'f', 2); });
        rows->addWidget(size_);
        mirror_ = new QCheckBox(words("mirror"), this);
        mirror_->setObjectName(QStringLiteral("libraryPlaceMirror"));
        mirror_->setToolTip(words("mirrorTip"));
        rows->addWidget(mirror_);
        auto* buttons = new QHBoxLayout();
        buttons->addStretch(1);
        auto* cancel = button(words("cancel"), "libraryPlaceCancel", this);
        done_ = button(words("done"), "libraryPlaceDone", this, true);
        buttons->addWidget(cancel);
        buttons->addWidget(done_);
        rows->addLayout(buttons);
        connect(turn_, &ValueSlider::valueChanged, this, [this](double v) {
            if (LibraryPlacing* p = placing()) p->setTurn(static_cast<float>(v));
        });
        connect(size_, &ValueSlider::valueChanged, this, [this](double v) {
            if (LibraryPlacing* p = placing()) p->setSize(static_cast<float>(v));
        });
        connect(mirror_, &QCheckBox::toggled, this, [this, window](bool on) {
            if (LibraryPlacing* p = placing()) window->tried([&] { p->setMirror(on); });
        });
        connect(cancel, &QPushButton::clicked, this, [this] { main_->endLibraryPlacing(false); });
        connect(done_, &QPushButton::clicked, this, [this] { main_->endLibraryPlacing(true); });
        hide();
    }

    void open(const QString& asset, const QString& mesh) {
        title_->setText(words("placing", {{"name", asset.toStdString()}, {"mesh", mesh.toStdString()}}));
        refresh();
        show();
    }
    void refresh() {
        const LibraryPlacing* p = main_->libraryPlacing();
        if (!p) return;
        filling_ = true;
        turn_->setValue(p->placing().placer().turn());
        size_->setValue(p->placing().placer().size());
        mirror_->setChecked(p->placing().mirror());
        done_->setEnabled(p->ready());
        mirror_->setVisible(p->placing().placer().anchor().patch);  // (a whole head of hair has no other side)
        hint_->setText(words(p->placing().way() != "hand" ? "placeThere" : p->placing().placer().down() ? "placeDown" : "placeFirst"));
        filling_ = false;
    }

private:
    LibraryPlacing* placing() const { return filling_ ? nullptr : main_->libraryPlacing(); }
    ValueSlider* slider(const char* name, const char* caption, const char* tip) {
        auto* s = new ValueSlider(this);
        s->setObjectName(QLatin1String(name));
        s->setCaption(words(caption));
        s->setToolTip(words(tip));
        return s;
    }

    MainWindow* main_;
    bool filling_ = false;
    QLabel* title_ = nullptr;
    QLabel* hint_ = nullptr;
    ValueSlider* turn_ = nullptr;
    ValueSlider* size_ = nullptr;
    QCheckBox* mirror_ = nullptr;
    QPushButton* done_ = nullptr;
};

// ---- The link card --------------------------------------------------------------------------------
// The document's links: the original it is of the library, the open groom's link, or how many have a
// newer version (Maya's _LinkCard). Hidden when there is nothing to say.

class LibraryWindow::LinkCard : public QFrame {
public:
    struct Row {
        QString text;
        std::string bar;   // the buttons' list in lists/library
        std::string main;  // the button that stands out
        std::map<std::string, std::function<void()>> does;
        std::set<std::string> off;
    };
    explicit LinkCard(QWidget* parent) : QFrame(parent) {
        rows_ = cardRows(this, "libraryLinkCard");
        hide();
    }
    // Rows of the same buttons keep them: a click on this window from another one fills the card between
    // its press and its release (the window is activated), and a button made anew never gets that click.
    void fill(const std::vector<Row>& rows) {
        const auto same = [](const Row& a, const Row& b) {
            return a.bar == b.bar && a.main == b.main &&
                   std::equal(a.does.begin(), a.does.end(), b.does.begin(), b.does.end(), [](const auto& x, const auto& y) { return x.first == y.first; });
        };
        const bool keep = content_ && std::equal(filled_.begin(), filled_.end(), rows.begin(), rows.end(), same);
        filled_ = rows;
        if (keep) {
            for (std::size_t i = 0; i < rows.size(); ++i) {
                texts_[i]->setText(rows[i].text);
                for (const auto& [id, b] : buttons_[i]) b->setEnabled(rows[i].off.count(id) == 0);
            }
            setVisible(!rows.empty());
            return;
        }
        texts_.clear();
        buttons_.assign(rows.size(), {});
        if (content_) {
            rows_->removeWidget(content_);
            content_->hide();
            content_->setObjectName({});
            for (QPushButton* b : content_->findChildren<QPushButton*>()) b->setObjectName({});
            content_->deleteLater();  // (one of its buttons may be what was clicked)
        }
        content_ = new QWidget(this);
        auto* column = new QVBoxLayout(content_);
        column->setContentsMargins(0, 0, 0, 0);
        column->setSpacing(6);
        for (std::size_t i = 0; i < rows.size(); ++i) {
            const Row& row = rows[i];
            QLabel* text = textLine("subheading", true, content_);
            texts_.push_back(text);
            text->setStyleSheet(QStringLiteral("padding-top: 0px;"));
            text->setText(row.text);
            column->addWidget(text);
            auto* line = new QHBoxLayout();
            line->setSpacing(6);
            line->addStretch(1);
            for (const ui::json& entry : ui::Definitions::shipped().get("lists/library/" + row.bar)) {
                const std::string id = entry.get<std::string>();
                if (row.does.count(id) == 0) continue;
                QPushButton* b = button(actionText("label", id), qPrintable(QString::fromStdString(id).replace(QLatin1Char('.'), QLatin1Char('_'))),
                                        content_, id == row.main);
                b->setToolTip(actionText("tip", id));
                b->setEnabled(row.off.count(id) == 0);
                connect(b, &QPushButton::clicked, this, [this, i, id] {
                    const std::function<void()> run = filled_[i].does.at(id);  // (a copy: it may fill the card)
                    run();
                });
                buttons_[i][id] = b;
                line->addWidget(b);
            }
            column->addLayout(line);
        }
        rows_->addWidget(content_);
        content_->show();
        setVisible(!rows.empty());
    }

private:
    QVBoxLayout* rows_ = nullptr;
    QWidget* content_ = nullptr;
    std::vector<Row> filled_;  // what it shows, and its parts by row
    std::vector<QLabel*> texts_;
    std::vector<std::map<std::string, QPushButton*>> buttons_;
};

// ---- The window ----------------------------------------------------------------------------------

LibraryWindow::LibraryWindow(MainWindow* main, QWidget* parent) : QWidget(parent, Qt::Window), main_(main) {
    setObjectName(QStringLiteral("libraryWindow"));
    setWindowTitle(words("title"));
    resize(480, 680);
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(10, 10, 10, 10);
    outer->setSpacing(8);

    auto* head = new QHBoxLayout();
    head->setSpacing(4);
    search_ = new QLineEdit(this);
    search_->setObjectName(QStringLiteral("librarySearch"));
    search_->setPlaceholderText(words("search"));
    search_->setClearButtonEnabled(true);
    connect(search_, &QLineEdit::textChanged, this, [this] { fill(); });
    head->addWidget(search_, 1);
    QToolButton* more = rowMenuButton(words("moreTip"), [this](QMenu* menu) { fillMore(menu); }, {}, this);
    more->setObjectName(QStringLiteral("libraryMore"));
    head->addWidget(more);
    outer->addLayout(head);

    FlowLayout* flow = nullptr;
    QWidget* segments = segmentRow(this, &flow);
    flow->setMaxColumns(4);
    const std::pair<const char*, const char*> kinds[] = {{"all", ""}, {"grooms", "groom"}, {"scalps", "scalp"}, {"favorites", "favorites"}};
    for (const auto& [key, kind] : kinds) {
        QToolButton* chip = makeChip(words(key), words(std::string(key) + "Tip"), segments);
        chip->setObjectName(QStringLiteral("libraryKind_%1").arg(QLatin1String(key)));
        const QString k = QLatin1String(kind);
        connect(chip, &QToolButton::clicked, this, [this, k] { setKind(k); });
        flow->addWidget(chip);
        kinds_.emplace_back(k, chip);
    }
    kinds_.front().second->setChecked(true);
    outer->addWidget(segments);
    tagHolder_ = new QVBoxLayout();
    tagHolder_->setContentsMargins(0, 0, 0, 0);
    outer->addLayout(tagHolder_);

    list_ = new QListWidget(this);
    list_->setObjectName(QStringLiteral("libraryList"));
    list_->setProperty("role", "rows");
    list_->setFrameShape(QFrame::NoFrame);
    list_->setViewMode(QListView::IconMode);
    list_->setResizeMode(QListView::Adjust);
    list_->setMovement(QListView::Static);
    list_->setUniformItemSizes(true);
    list_->setMouseTracking(true);
    list_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    list_->setItemDelegate(new AssetDelegate(this, [this](const QString& path) -> const GroomAsset* {
        const auto it = std::find_if(assets_.begin(), assets_.end(), [&](const GroomAsset& a) { return qs(a.path) == path; });
        return it == assets_.end() ? nullptr : &*it;
    }));
    list_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(list_, &QListWidget::customContextMenuRequested, this, [this](const QPoint& at) {
        QListWidgetItem* item = list_->itemAt(at);
        if (!item) return;
        list_->setCurrentItem(item);
        assetMenu()->popup(list_->viewport()->mapToGlobal(at));
    });
    connect(list_, &QListWidget::itemDoubleClicked, this, [this] { run("library.add"); });
    connect(list_, &QListWidget::itemSelectionChanged, this, [this] { refreshTargets(); });
    outer->addWidget(list_, 1);

    empty_ = new QWidget(this);
    auto* column = new QVBoxLayout(empty_);
    column->setSpacing(6);
    column->addStretch(1);
    column->addWidget(emptyIcon(QStringLiteral("layers"), empty_), 0, Qt::AlignHCenter);
    emptyTitle_ = textLine("emptyTitle", true, empty_);
    emptyText_ = textLine("emptyText", true, empty_);
    for (QLabel* l : {emptyTitle_, emptyText_}) {
        l->setAlignment(Qt::AlignCenter);
        column->addWidget(l);
    }
    column->addStretch(2);
    outer->addWidget(empty_, 1);

    card_ = new SaveCard(this);
    outer->addWidget(card_);
    placeCard_ = new PlaceCard(this, main_);
    outer->addWidget(placeCard_);
    linkCard_ = new LinkCard(this);
    outer->addWidget(linkCard_);

    auto* where = new QHBoxLayout();
    where->setSpacing(6);
    goesOn_ = new QComboBox(this);
    goesOn_->setObjectName(QStringLiteral("libraryGoesOn"));
    goesOn_->setToolTip(words("goesOnTip"));
    connect(goesOn_, &QComboBox::currentIndexChanged, this, [this] {
        if (!filling_) refreshTargets();
    });
    auto* label = new QLabel(words("goesOn"), this);
    label->setToolTip(words("goesOnTip"));
    goesOnRow_ = fieldRow(this, label, goesOn_);
    where->addWidget(goesOnRow_, 1);
    where_ = textLine("about", true, this);
    where_->setObjectName(QStringLiteral("libraryWhere"));
    where->addWidget(where_, 1);
    size_ = new QSlider(Qt::Horizontal, this);
    size_->setObjectName(QStringLiteral("librarySize"));
    size_->setRange(72, 256);
    size_->setFixedWidth(90);
    size_->setToolTip(words("sizeTip"));
    size_->setValue(QSettings().value(kSizeKey, 120).toInt());
    connect(size_, &QSlider::valueChanged, this, [this](int value) {
        QSettings().setValue(kSizeKey, value);
        list_->doItemsLayout();
        list_->viewport()->update();
    });
    where->addWidget(new PictureMark(12, this));
    where->addWidget(size_);
    where->addWidget(new PictureMark(18, this));
    outer->addLayout(where);

    auto* buttons = new QHBoxLayout();
    buttons->setSpacing(6);
    saveGroom_ = button(actionText("label", "library.saveGroom"), "librarySaveGroom", this);
    saveScalp_ = button(actionText("label", "library.saveScalp"), "librarySaveScalp", this);
    add_ = button(actionText("label", "library.add"), "libraryAdd", this, true);
    add_->setToolTip(actionText("tip", "library.add"));
    connect(saveGroom_, &QPushButton::clicked, this, [this] { run("library.saveGroom"); });
    connect(saveScalp_, &QPushButton::clicked, this, [this] { run("library.saveScalp"); });
    connect(add_, &QPushButton::clicked, this, [this] { run("library.add"); });
    buttons->addWidget(saveGroom_);
    buttons->addWidget(saveScalp_);
    buttons->addStretch(1);
    linked_ = new QCheckBox(actionText("label", "library.linked"), this);
    linked_->setObjectName(QStringLiteral("libraryLinked"));
    linked_->setToolTip(actionText("tip", "library.linked"));
    buttons->addWidget(linked_);
    buttons->addWidget(add_);
    outer->addLayout(buttons);
    status_ = textLine("about", true, this);
    status_->setObjectName(QStringLiteral("libraryStatus"));
    status_->hide();
    outer->addWidget(status_);

    setFont(theme::uiFont(13));
    setStyleSheet(theme::styleSheet() + QStringLiteral("QWidget#libraryWindow { background: %1; } QLabel, QCheckBox { color: %2; }")
                                            .arg(theme::uiColor("panel").name(), theme::text().name()));
    setAttribute(Qt::WA_StyledBackground, true);
    reload();
}

// ---- The assets ----------------------------------------------------------------------------------

void LibraryWindow::reload(const QString& select) {
    const GroomAsset* was = current();
    const QString wanted = !select.isEmpty() ? select : was ? qs(was->path) : QString();
    assets_ = listGroomAssets(groomLibraryDirs());
    std::vector<std::string> tags = groomAssetTags(assets_);
    if (std::find(tags.begin(), tags.end(), tag_) == tags.end()) tag_.clear();
    if (tags.size() > kTagsShown) tags.resize(kTagsShown);
    if (!tag_.empty() && std::find(tags.begin(), tags.end(), tag_) == tags.end()) tags.push_back(tag_);
    fillTags(tags);
    fill(wanted);
}

void LibraryWindow::fillTags(const std::vector<std::string>& tags) {
    if (tagRow_) {
        tagHolder_->removeWidget(tagRow_);
        tagRow_->hide();
        tagRow_->deleteLater();  // (one of its pills may be what was clicked)
        tagRow_ = nullptr;
    }
    tags_.clear();
    if (tags.empty()) return;
    FlowLayout* flow = nullptr;
    tagRow_ = pillRow(this, &flow);
    for (const std::string& tag : tags) {
        QToolButton* pill = makePill(qs(tag), words("tagTip", {{"tag", tag}}), tagRow_);
        pill->setObjectName(QStringLiteral("libraryTag_%1").arg(qs(tag)));
        pill->setChecked(tag == tag_);
        connect(pill, &QToolButton::clicked, this, [this, tag](bool on) { setTag(on ? qs(tag) : QString()); });
        flow->addWidget(pill);
        tags_.push_back(pill);
    }
    tagHolder_->addWidget(tagRow_);
}

void LibraryWindow::setTag(const QString& tag) {
    tag_ = tag.toStdString();
    for (QToolButton* pill : tags_) pill->setChecked(pill->text() == tag);
    fill();
}

void LibraryWindow::setKind(const QString& kind) {
    for (const auto& [k, chip] : kinds_) chip->setChecked(k == kind);
    fill();
}

void LibraryWindow::fill(const QString& select) {
    const GroomAsset* was = current();
    const QString wanted = !select.isEmpty() ? select : was ? qs(was->path) : QString();
    GroomAssetFilter filter;
    filter.text = search_->text().toStdString();
    filter.tag = tag_;
    filter.newestFirst = newest_;
    for (const auto& [kind, chip] : kinds_) {
        if (!chip->isChecked()) continue;
        filter.favorites = kind == QStringLiteral("favorites");
        if (!filter.favorites) filter.kind = kind.toStdString();
    }
    const std::vector<GroomAsset> shown = filterGroomAssets(assets_, filter);
    links_ = main_->libraryLinks();
    {
        const QSignalBlocker quiet(list_);
        list_->clear();
        for (const GroomAsset& a : shown) {
            auto* item = new QListWidgetItem(qs(a.name), list_);
            item->setData(kPathRole, qs(a.path));
            QStringList tip{qs(a.name)}, grooms, tags;
            if (const std::vector<std::string> old = behind(a.path); !old.empty()) tip << words("badgeTip", {{"grooms", joined(old, ", ")}});
            for (const std::string& g : a.grooms) grooms << qs(g);
            for (const std::string& t : a.tags) tags << qs(t);
            if (a.kind == "scalp") tip << tr("A scalp to start a groom on");
            else if (grooms.size() > 1) tip << tr("Grooms: %1").arg(grooms.join(QStringLiteral(", ")));
            if (!tags.isEmpty()) tip << tr("Tags: %1").arg(tags.join(QStringLiteral(", ")));
            item->setToolTip(tip.join(QLatin1Char('\n')));
            if (qs(a.path) == wanted) list_->setCurrentItem(item);
        }
    }
    list_->setVisible(!shown.empty());
    empty_->setVisible(shown.empty());
    emptyTitle_->setText(words(assets_.empty() ? "empty" : "nothing"));
    emptyText_->setText(words(assets_.empty() ? "emptyAbout" : "nothingAbout"));
    refreshTargets();
}

QStringList LibraryWindow::shownNames() const {
    QStringList out;
    for (int i = 0; i < list_->count(); ++i) out << list_->item(i)->text();
    return out;
}

const GroomAsset* LibraryWindow::current() const {
    const QList<QListWidgetItem*> items = list_->selectedItems();
    if (items.isEmpty()) return nullptr;
    const QString path = items.front()->data(kPathRole).toString();
    const auto it = std::find_if(assets_.begin(), assets_.end(), [&](const GroomAsset& a) { return qs(a.path) == path; });
    return it == assets_.end() ? nullptr : &*it;
}

bool LibraryWindow::pick(const QString& name) {
    for (int i = 0; i < list_->count(); ++i) {
        if (list_->item(i)->text() != name) continue;
        list_->setCurrentRow(i);
        return true;
    }
    return false;
}

QSize LibraryWindow::pictureSize() const { return {size_->value(), size_->value()}; }

QPixmap LibraryWindow::picture(const GroomAsset& asset) const {
    if (asset.picture.empty()) return {};
    const QFileInfo file(qs(asset.picture));
    if (!file.isFile()) return {};
    auto& [stamp, kept] = pictures_[file.absoluteFilePath()];
    // At the size shown, filtered down once (drawn at a quarter of its own it would skip pixels).
    const int side = static_cast<int>(std::ceil(size_->value() * devicePixelRatioF()));
    if (kept.isNull() || stamp != file.lastModified() || kept.width() != side) {
        const QImage image(file.absoluteFilePath());
        if (image.isNull()) return {};
        stamp = file.lastModified();
        kept = QPixmap::fromImage(image.scaled(side, side, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
    }
    return kept;
}

void LibraryWindow::showAsset(const GroomAsset& asset) {
    reload(qs(asset.path));
    if (!current() || current()->path != asset.path) {  // whatever was searched for: the asset in sight
        {
            const QSignalBlocker quiet(search_);
            search_->clear();
        }
        tag_.clear();
        for (const auto& [kind, chip] : kinds_) chip->setChecked(kind.isEmpty());
        reload(qs(asset.path));
    }
    if (list_->currentItem()) list_->scrollToItem(list_->currentItem());
}

// ---- Where it goes -------------------------------------------------------------------------------

void LibraryWindow::refreshTargets() {
    const LibraryTarget was = target();
    const std::vector<LibraryTarget> targets = main_->libraryTargets();
    filling_ = true;
    goesOn_->clear();
    int now = 0;  // the open groom's scalp, until another is picked
    for (const LibraryTarget& t : targets) {
        goesOn_->addItem(t.name, QVariantList{static_cast<int>(t.on), t.index});
        if (t.on == was.on && t.name == was.name) now = goesOn_->count() - 1;
    }
    goesOn_->addItem(words("ownScalp"), QVariantList{static_cast<int>(LibraryTarget::On::Own), 0});
    if (!targets.empty() && was.on == LibraryTarget::On::Own && goesOn_->property("chosen").toBool()) now = goesOn_->count() - 1;
    goesOn_->setCurrentIndex(now);
    goesOn_->setProperty("chosen", !targets.empty());  // (Own with no document open is no choice)
    filling_ = false;

    const GroomAsset* asset = current();
    const bool placing = main_->libraryPlacing() != nullptr, open = main_->document() != nullptr;
    const bool choose = open && !(asset && asset->kind == "scalp");
    goesOnRow_->setVisible(choose);
    goesOnRow_->setEnabled(!placing);
    where_->setVisible(!choose);
    where_->setText(asset ? words(asset->kind == "scalp" ? "whereScalp" : "whereOwn") : QString());
    saveGroom_->setEnabled(open && !placing);
    saveGroom_->setToolTip(open ? actionText("tip", "library.saveGroom", {{"groom", main_->document()->displayName()}}) : words("noGroom"));
    saveScalp_->setEnabled(open && !placing);
    saveScalp_->setToolTip(open ? actionText("tip", "library.saveScalp", {{"mesh", meshToSave().name.toStdString()}}) : words("noMesh"));
    add_->setEnabled(asset && !placing);
    linked_->setEnabled(!placing && asset && asset->kind == "groom");
    list_->setEnabled(!placing);
    refreshLinks();
}

// ---- Linked grooms -------------------------------------------------------------------------------

std::vector<std::string> LibraryWindow::behind(const std::string& path) const {
    std::vector<std::string> out;
    for (const LibraryLink& l : links_) {
        if (l.state == GroomLinkState::Update && l.path.toStdString() == path) out.push_back(l.name.toStdString());
    }
    return out;
}

void LibraryWindow::refreshLinks() {
    links_ = main_->libraryLinks();
    std::vector<LinkCard::Row> rows;
    if (const QString path = main_->libraryOriginal(); !path.isEmpty()) {
        const auto link = std::find_if(links_.begin(), links_.end(), [](const LibraryLink& l) { return l.state == GroomLinkState::Editing; });
        rows.push_back({words("editing", {{"name", link->assetName.toStdString()}}), "editBar", "library.saveOriginal",
                        {{"library.saveOriginal", [this] { run("library.saveOriginal"); }}, {"library.closeOriginal", [this] { run("library.closeOriginal"); }}}, {}});
    }
    bool openBehind = false;
    for (const LibraryLink& l : links_) {
        if (l.groom != main_->activeGroom() || l.state == GroomLinkState::Editing) continue;
        openBehind = l.state == GroomLinkState::Update;
        const bool missing = l.state == GroomLinkState::Missing;
        LinkCard::Row row;
        row.text = words(openBehind ? "linkUpdate" : missing ? "linkMissing" : "linkCurrent",
                         {{"groom", l.name.toStdString()}, {"name", l.assetName.toStdString()}});
        row.bar = "linkBar";
        row.main = "library.update";
        row.does = {{"library.update", [this, i = l.groom] { tried([&] { updateLinks({i}); }); }},
                    {"library.editOriginal", [this, path = l.path] { tried([&] { editOriginal(path); }); }},
                    {"library.makeLocal", [this] { run("library.makeLocal"); }}};
        if (!openBehind) row.off.insert("library.update");
        if (missing) row.off.insert("library.editOriginal");
        rows.push_back(std::move(row));
    }
    const auto count = std::count_if(links_.begin(), links_.end(), [](const LibraryLink& l) { return l.state == GroomLinkState::Update; });
    if (count > (openBehind ? 1 : 0)) {
        rows.push_back({words("linksBehind", {{"count", static_cast<int>(count)}}), "linksBar", "library.updateAll",
                        {{"library.updateAll", [this] { run("library.updateAll"); }}}, {}});
    }
    if (main_->libraryPlacing()) rows.clear();
    linkCard_->fill(rows);
    list_->viewport()->update();  // (the badges)
}

void LibraryWindow::updateLinks(std::vector<int> grooms) {
    std::vector<std::string> left;
    const QStringList done = main_->updateFromLibrary(std::move(grooms), &left);
    fill();
    say((done.isEmpty() ? words("upToDate") : words("updated", {{"names", done.join(QStringLiteral(", ")).toStdString()}})) +
            (left.empty() ? QString() : words("leftOut", {{"what", joined(left)}})),
        !left.empty());
}

void LibraryWindow::editOriginal(const QString& path) {
    main_->editLibraryOriginal(path, [this] {
        fill();
        say(words("editOriginal"));
    });
}

void LibraryWindow::saveOriginal() {
    std::vector<std::string> left;
    const GroomAsset saved = main_->saveLibraryOriginal(&left);
    reload(qs(saved.path));
    say(words("savedOriginal", {{"name", saved.name}}) + (left.empty() ? QString() : words("leftOut", {{"what", joined(left)}})), !left.empty());
}

LibraryTarget LibraryWindow::target() const {
    LibraryTarget out;
    const QVariantList v = goesOn_->currentData().toList();
    if (v.size() != 2) return out;
    out.on = static_cast<LibraryTarget::On>(v[0].toInt());
    out.index = v[1].toInt();
    out.name = goesOn_->currentText();
    return out;
}

bool LibraryWindow::setTarget(const QString& name) {
    const int i = goesOn_->findText(name);
    if (i < 0) return false;
    goesOn_->setCurrentIndex(i);
    return true;
}

LibraryTarget LibraryWindow::meshToSave() const {
    const LibraryTarget t = target();
    if (t.on != LibraryTarget::On::Own) return t;
    const std::vector<LibraryTarget> targets = main_->libraryTargets();
    return targets.empty() ? t : targets.front();
}

// ---- Doing ---------------------------------------------------------------------------------------

void LibraryWindow::say(const QString& text, bool warning) {
    const QString role = warning ? QStringLiteral("status") : QStringLiteral("about");
    if (status_->property("role").toString() != role) {
        status_->setProperty("role", role);
        status_->style()->unpolish(status_);
        status_->style()->polish(status_);
    }
    status_->setText(text);
    status_->setVisible(!text.isEmpty());
    status_->repaint();  // (what follows may take a while)
}

QString LibraryWindow::status() const { return status_->text(); }

bool LibraryWindow::tried(const std::function<void()>& what) {
    say({});
    try {
        what();
        return true;
    } catch (const std::exception& e) {
        say(QString::fromUtf8(e.what()), true);
        return false;
    }
}

void LibraryWindow::run(const std::string& id, bool checked, const std::string& folder) {
    using Do = void (LibraryWindow::*)();
    static const std::map<std::string, Do> kDo = {
        {"library.saveGroom", &LibraryWindow::beginSave},     {"library.saveScalp", &LibraryWindow::beginSaveScalp},
        {"library.matchPoints", &LibraryWindow::matchPoints}, {"library.rename", &LibraryWindow::rename},
        {"library.newPicture", &LibraryWindow::newPicture},
        {"library.saveOver", &LibraryWindow::saveOver},       {"library.previous", &LibraryWindow::previousVersion},
        {"library.remove", &LibraryWindow::remove},           {"library.addFolder", &LibraryWindow::addFolder},
        {"library.saveOriginal", &LibraryWindow::saveOriginal},
    };
    tried([&] {
        if (const auto it = kDo.find(id); it != kDo.end()) {
            (this->*it->second)();
        } else if (id == "library.add" || id == "library.addOwnScalp") {
            add(id == "library.addOwnScalp");
        } else if (id == "library.favorite" || id == "library.unfavorite") {
            favorite(id == "library.favorite");
        } else if (id == "library.linked") {
            linked_->setChecked(checked);
        } else if (id == "library.update") {  // (the picked asset's)
            std::vector<int> grooms;
            for (const LibraryLink& l : links_) {
                if (l.state == GroomLinkState::Update && current() && l.path == qs(current()->path)) grooms.push_back(l.groom);
            }
            if (!grooms.empty()) updateLinks(grooms);
        } else if (id == "library.updateAll") {
            updateLinks({});
        } else if (id == "library.editOriginal") {
            if (current()) editOriginal(qs(current()->path));
        } else if (id == "library.closeOriginal") {
            main_->closeLibraryOriginal();
            fill();
        } else if (id == "library.makeLocal") {
            const std::string name = main_->document() ? main_->document()->displayName() : std::string();
            main_->makeGroomLocal(main_->activeGroom());
            say(words("madeLocal", {{"groom", name}}));
        } else if (id == "library.showFolder") {
            if (current()) openInFiles(QFileInfo(qs(current()->path)).absolutePath());
        } else if (id == "library.openFolder") {
            const QString shown = qs(folder.empty() ? groomLibraryUserDir() : folder);
            QDir().mkpath(shown);
            openInFiles(shown);
        } else if (id == "library.dropFolder") {
            dropFolder(folder);
        } else if (id == "library.newest") {
            newest_ = checked;
            fill();
        } else if (id == "library.refresh") {
            reload();
        }
    });
}

void LibraryWindow::add(bool ownScalp) {
    if (!current() || main_->libraryPlacing()) return;
    const GroomAsset asset = *current();
    const LibraryTarget on = ownScalp || asset.kind == "scalp" ? LibraryTarget{} : target();
    if (on.on != LibraryTarget::On::Own && main_->libraryWay(qs(asset.path), on) == QStringLiteral("hand")) {
        place();
        return;
    }
    say(words("adding", {{"name", asset.name}}));
    const bool linked = linked_->isChecked() && asset.kind == "groom";
    const LibraryAdded made = main_->addFromLibrary(qs(asset.path), on, linked);
    if (asset.kind == "scalp") {
        say(words("addedScalp", {{"name", asset.name}}));
    } else {
        sayAdded(asset.name, made, on, linked, false);
    }
}

void LibraryWindow::sayAdded(const std::string& name, const LibraryAdded& made, const LibraryTarget& on, bool linked, bool both) {
    const bool match = made.way == QStringLiteral("markers");
    const char* said = on.on == LibraryTarget::On::Own         ? "added"
                       : match                                 ? "otherShape"
                       : made.way == QStringLiteral("bounds")  ? "addedFitted"
                       : both                                  ? "addedBoth"
                                                               : "addedOn";
    QString text = words(said, {{"name", name},
                                {"mesh", on.name.toStdString()},
                                {"again", actionText("label", "library.matchPoints").toStdString()}});
    if (linked && !match) text += words("addedLinked");
    if (!made.left.empty()) text += words("notThere", {{"what", joined(made.left)}});
    if (match) main_->matchLibraryPoints(on);
    say(text, match || !made.left.empty());
}

void LibraryWindow::place() {
    if (!current()) return;
    const LibraryTarget on = target();
    if (on.on == LibraryTarget::On::Own) throw std::runtime_error(words("noTarget").toStdString());
    card_->closeCard();
    adding_ = qs(current()->name);
    addingOn_ = on;
    say(words("adding", {{"name", current()->name}}));
    main_->startLibraryPlacing(qs(current()->path), on, linked_->isChecked());
    say({});
    placeCard_->open(adding_, on.name);
    refreshTargets();
    main_->activateWindow();  // (the viewport takes Enter and Esc)
}

void LibraryWindow::refreshPlacing() { placeCard_->refresh(); }

void LibraryWindow::placingEnded(const LibraryAdded* added, bool bothSides, const QString& failed) {
    placeCard_->hide();
    refreshTargets();
    if (added) {
        sayAdded(adding_.toStdString(), *added, addingOn_, linked_->isChecked(), bothSides);
    } else {
        say(failed, true);
    }
}

void LibraryWindow::matchPoints() {
    if (!current()) return;
    const LibraryTarget on = target();
    if (on.on == LibraryTarget::On::Own) throw std::runtime_error(words("noTarget").toStdString());
    main_->addFromLibrary(qs(current()->path), {}, linked_->isChecked());
    main_->matchLibraryPoints(on);
    say(words("matchPoints"));
}

void LibraryWindow::beginSave() {
    GroomDocument* groom = main_->document();
    if (!groom) throw std::runtime_error(words("noGroom").toStdString());
    const int active = main_->activeGroom();
    std::vector<int> every{active};
    QStringList others;
    for (int i = 0; i < main_->groomCount(); ++i) {
        if (i == active) continue;
        every.push_back(i);
        others << qs(main_->groomAt(i)->displayName());
    }
    const auto taken = [every, active](bool with) { return with ? every : std::vector<int>{active}; };
    SaveCard::Asked asked;
    asked.title = words("saveGroomTitle");
    asked.ok = words("save");
    asked.name = qs(groom->displayName()).replace(QLatin1Char('_'), QLatin1Char(' '));
    asked.folders = groomLibraryDirs();
    asked.others = others.join(QStringLiteral(", "));
    asked.about = words("sharesMesh");
    asked.pictureWith = [this, taken](bool with) { return main_->libraryPictureOf(taken(with)); };
    asked.picture = asked.pictureWith(false);
    asked.accept = [this, taken](const GroomAssetInfo& info, const std::string& folder, bool with) {
        tried([&] {
            say(words("saving", {{"name", info.name}}));
            std::vector<std::string> left;
            const GroomAsset asset = main_->saveGroomsToLibrary(taken(with), info, folder, {}, card_->picture(), &left);
            card_->closeCard();
            showAsset(asset);
            say(words("saved", {{"name", asset.name}}) + (left.empty() ? QString() : words("leftOut", {{"what", joined(left)}})), !left.empty());
        });
    };
    card_->open(std::move(asked));
}

void LibraryWindow::beginSaveScalp() {
    const LibraryTarget mesh = meshToSave();
    if (!main_->document() || mesh.on == LibraryTarget::On::Own) throw std::runtime_error(words("noMesh").toStdString());
    SaveCard::Asked asked;
    asked.title = words("saveScalpTitle");
    asked.ok = words("save");
    asked.name = QString(mesh.name).replace(QLatin1Char('_'), QLatin1Char(' '));
    asked.folders = groomLibraryDirs();
    asked.picture = main_->libraryPictureOf(mesh);
    asked.accept = [this, mesh](const GroomAssetInfo& info, const std::string& folder, bool) {
        tried([&] {
            const GroomAsset asset = main_->saveScalpToLibrary(mesh, info, folder, {}, card_->picture());
            card_->closeCard();
            showAsset(asset);
            say(words("saved", {{"name", asset.name}}));
        });
    };
    card_->open(std::move(asked));
}

void LibraryWindow::saveOver() {
    if (!current()) return;
    const GroomAsset asset = *current();
    if (!main_->document()) throw std::runtime_error(words(asset.kind == "scalp" ? "noMesh" : "noGroom").toStdString());
    GroomAssetInfo info;
    info.name = asset.name;
    info.kind = asset.kind;
    info.tags = asset.tags;
    say(words("saving", {{"name", asset.name}}));
    std::vector<std::string> left;
    GroomAsset done;
    if (asset.kind == "scalp") {
        const LibraryTarget mesh = meshToSave();
        done = main_->saveScalpToLibrary(mesh, info, {}, asset.path, main_->libraryPictureOf(mesh));
    } else {
        // Several kept together: the document's grooms together again; one: the open groom.
        std::vector<int> grooms{main_->activeGroom()};
        for (int i = 0; asset.grooms.size() > 1 && i < main_->groomCount(); ++i) {
            if (i != main_->activeGroom()) grooms.push_back(i);
        }
        done = main_->saveGroomsToLibrary(grooms, info, {}, asset.path, main_->libraryPictureOf(grooms), &left);
    }
    reload(qs(done.path));
    say(words("savedOver", {{"name", done.name}}) + (left.empty() ? QString() : words("leftOut", {{"what", joined(left)}})));
}

void LibraryWindow::rename() {
    if (!current()) return;
    SaveCard::Asked asked;
    asked.title = words("renameTitle");
    asked.ok = words("done");
    asked.name = qs(current()->name);
    asked.tags = current()->tags;
    if (!current()->picture.empty()) asked.picture = QImage(qs(current()->picture));
    asked.accept = [this, path = current()->path](const GroomAssetInfo& info, const std::string&, bool) {
        tried([&] {
            const GroomAsset changed = editGroomAsset(path, info.name, info.tags);
            card_->closeCard();
            showAsset(changed);
        });
    };
    card_->open(std::move(asked));
}

void LibraryWindow::favorite(bool on) {
    if (!current()) return;
    const std::string path = current()->path;
    setGroomAssetFavorite(path, on);
    reload(qs(path));
}

void LibraryWindow::newPicture() {
    if (!current()) return;
    if (!main_->document()) throw std::runtime_error(words("noPictured").toStdString());
    const QString path = qs(current()->path);
    const QImage image = main_->libraryPictureOf(std::vector<int>{main_->activeGroom()}, true);
    if (image.isNull() || !image.save(qs(groomAssetPicturePath(path.toStdString())))) {
        throw std::runtime_error(words("noPicture").toStdString());
    }
    reload(path);
}

void LibraryWindow::previousVersion() {
    if (!current()) return;
    const GroomAsset asset = restorePreviousGroomAsset(current()->path);
    reload(qs(asset.path));
    say(words("previous", {{"name", asset.name}}));
}

void LibraryWindow::remove() {
    if (!current()) return;
    const std::string name = current()->name, folder = removeGroomAsset(current()->path);
    reload();
    say(words("removed", {{"name", name}, {"folder", folder}}));
}

void LibraryWindow::addFolder() {
    const QString folder = QFileDialog::getExistingDirectory(this, actionText("label", "library.addFolder"));
    if (folder.isEmpty()) return;
    std::vector<std::string> folders = groomLibraryFolders();
    folders.push_back(folder.toStdString());
    setGroomLibraryFolders(folders);
    reload();
}

void LibraryWindow::dropFolder(const std::string& folder) {
    std::vector<std::string> kept = groomLibraryFolders();
    kept.erase(std::remove(kept.begin(), kept.end(), folder), kept.end());
    setGroomLibraryFolders(kept);
    reload();
}

// ---- The menus -----------------------------------------------------------------------------------

ui::Bindings LibraryWindow::bindings() {
    ui::Bindings out;
    const ui::Definitions& d = ui::Definitions::shipped();
    for (const char* list : {"lists/library/context", "lists/library/more"}) {
        for (const std::string& id : d.listedIds(d.get(list))) {
            ui::Binding b;
            b.trigger = [this, id](const ui::json&, bool checked) { run(id, checked); };
            if (id == "library.newest") b.checked = [this](const ui::json&) { return newest_; };
            out[id] = std::move(b);
        }
    }
    return out;
}

QMenu* LibraryWindow::assetMenu() {
    std::set<std::string> state;
    if (const GroomAsset* a = current()) {
        if (a->kind == "groom") state.insert("asset.groom");
        if (a->favorite) state.insert("asset.favorite");
        if (a->ownFolder) state.insert("asset.ownFolder");
        if (a->previous) state.insert("asset.previous");
        if (!behind(a->path).empty()) state.insert("asset.update");
    }
    ui::FillOptions options;
    options.liveShortcuts = false;
    return listMenu(this, ui::Definitions::shipped().get("lists/library/context"), bindings(), options, state);
}

void LibraryWindow::fillMore(QMenu* menu) {
    const ui::Definitions& d = ui::Definitions::shipped();
    ui::FillOptions options;
    options.liveShortcuts = false;
    ui::fillMenu(menu, d.get("lists/library/more"), bindings(), options);
    const std::vector<std::string> added = groomLibraryFolders();
    for (const std::string& folder : groomLibraryDirs()) {
        QMenu* sub = menu->addMenu(folderLabel(folder));
        sub->menuAction()->setToolTip(qs(folder));
        ui::Bindings b;
        for (const char* id : {"library.openFolder", "library.dropFolder"}) {
            b[id].trigger = [this, id, folder](const ui::json&, bool) { run(id, false, folder); };
        }
        ui::FillOptions mine = options;
        if (std::find(added.begin(), added.end(), folder) != added.end()) mine.resolve.state->insert("folder.added");
        ui::fillMenu(sub, d.get("lists/library/folder"), b, mine);
    }
}

// ---- The window's own ----------------------------------------------------------------------------

void LibraryWindow::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    refreshTargets();
}

void LibraryWindow::closeEvent(QCloseEvent* event) {
    main_->endLibraryPlacing(false);
    card_->closeCard();
    QWidget::closeEvent(event);
}

void LibraryWindow::changeEvent(QEvent* event) {
    QWidget::changeEvent(event);
    // Back from another program or host: what it saved shows.
    if (event->type() != QEvent::ActivationChange || !status_ || !isActiveWindow() || card_->isVisible() || main_->libraryPlacing()) return;
    const std::vector<GroomAsset> found = listGroomAssets(groomLibraryDirs());
    const bool same = std::equal(found.begin(), found.end(), assets_.begin(), assets_.end(), [](const GroomAsset& a, const GroomAsset& b) {
        return a.path == b.path && a.modified == b.modified && a.name == b.name && a.tags == b.tags && a.favorite == b.favorite;
    });
    if (!same) reload();
}

}  // namespace groomlab::app
