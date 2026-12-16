// SPDX-License-Identifier: Apache-2.0
#pragma once

// GroomLab > Groom Library...: the saved grooms and scalps as a grid of pictures (Maya's
// ui/library_window.py, Blender's library_window.py; the wording and the menus are shared:
// engine/ui/lists.json "library"). Never modal.
//
//   - Find: type in the search (name, tag or groom), All / Grooms / Scalps / Favorites, a tag.
//   - Add: double-click a picture, or Add to Document. "Goes on" picks the mesh: the open groom's
//     scalp, another groom's, a prop, or the asset's own. A patch (brows, a beard) is placed by
//     hand in the viewport; a head of another shape opens the Transfer window to match points.
//   - Save: Save Groom... keeps the open groom (or every groom of the document together), Save
//     Scalp... its mesh. The card that opens has the picture taken and the name filled in.
//   - Linked, beside Add to Document: the groom follows the library. A picture saved again since is
//     marked Update; the card under the pictures updates the open groom, opens its original (as a
//     document: Save puts it back in the library) and cuts the link.
//   - Right-click a picture for the rest: rename, favorite, save over it, its previous version...

#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include <QDateTime>
#include <QFrame>
#include <QImage>
#include <QPixmap>
#include <QString>
#include <QStringList>
#include <QWidget>

#include "definitions.h"
#include "groomlab/groom_library.h"
#include "main_window.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSlider;
class QToolButton;
class QVBoxLayout;

namespace groomlab::app {

// The library's wording, shared by every host (engine/ui/lists.json "library", the app's own words where
// its "labels" have them), {names} filled.
QString libraryWords(const std::string& key, const ui::json& values = ui::json::object());

class LibraryWindow : public QWidget {
    Q_OBJECT
public:
    explicit LibraryWindow(MainWindow* main, QWidget* parent = nullptr);

    // The library read again (a save, another program's), `select` (an asset's path) picked.
    void reload(const QString& select = {});
    void refreshTargets();  // "Goes on" and the buttons, from the document
    void refreshPlacing();  // the place card, from the groom being placed
    // `added`: null when it was let go, or not added (`failed`: why).
    void placingEnded(const LibraryAdded* added, bool bothSides, const QString& failed);

    // What an id of the library's menus and buttons does ("library.add"...). `folder`: the one a
    // folder's submenu is for ("": the user's own library).
    void run(const std::string& id, bool checked = false, const std::string& folder = {});

    // ---- The parts (tests, scripts) ----
    QStringList shownNames() const;
    const GroomAsset* current() const;  // the picked one, null without
    bool pick(const QString& name);
    void place();  // the picked groom set down with the mouse on target() (what Add does with a patch)
    void setKind(const QString& kind);  // "", "groom", "scalp" or "favorites"
    void setTag(const QString& tag);
    bool setTarget(const QString& name);  // "Goes on"'s choice by its words; false: not one
    LibraryTarget target() const;
    std::vector<std::string> behind(const std::string& path) const;  // the grooms linked to an older version of the asset
    QString status() const;
    QMenu* assetMenu();  // the picked asset's, as a right click opens it (it deletes itself when it closes)
    QSize pictureSize() const;
    QPixmap picture(const GroomAsset& asset) const;  // null without one

protected:
    void closeEvent(QCloseEvent* event) override;
    void changeEvent(QEvent* event) override;
    void showEvent(QShowEvent* event) override;

private:
    class SaveCard;
    class PlaceCard;
    class LinkCard;
    void refreshLinks();
    void updateLinks(std::vector<int> grooms);
    void editOriginal(const QString& path);
    void saveOriginal();
    void fill(const QString& select = {});
    void fillTags(const std::vector<std::string>& tags);
    void fillMore(QMenu* menu);
    void say(const QString& text, bool warning = false);
    // `what` done, its error said in the window; false when it failed.
    bool tried(const std::function<void()>& what);
    void add(bool ownScalp);
    // What was added as `made` on `on`, said; a mesh of another shape: its points to be matched.
    void sayAdded(const std::string& name, const LibraryAdded& made, const LibraryTarget& on, bool linked, bool both);
    void matchPoints();
    void beginSave();
    void beginSaveScalp();
    void saveOver();
    void rename();
    void favorite(bool on);
    void newPicture();
    void previousVersion();
    void remove();
    void showAsset(const GroomAsset& asset);
    void addFolder();
    void dropFolder(const std::string& folder);
    ui::Bindings bindings();
    LibraryTarget meshToSave() const;

    MainWindow* main_;
    std::vector<GroomAsset> assets_;
    mutable std::map<QString, std::pair<QDateTime, QPixmap>> pictures_;
    std::string tag_;
    bool newest_ = false;
    bool filling_ = false;
    QString adding_;  // the asset being placed by hand, by name, and the mesh
    LibraryTarget addingOn_;
    QLineEdit* search_ = nullptr;
    std::vector<std::pair<QString, QToolButton*>> kinds_;
    QVBoxLayout* tagHolder_ = nullptr;
    QWidget* tagRow_ = nullptr;
    std::vector<QToolButton*> tags_;
    QListWidget* list_ = nullptr;
    QWidget* empty_ = nullptr;
    QLabel* emptyTitle_ = nullptr;
    QLabel* emptyText_ = nullptr;
    SaveCard* card_ = nullptr;
    PlaceCard* placeCard_ = nullptr;
    LinkCard* linkCard_ = nullptr;
    QCheckBox* linked_ = nullptr;
    std::vector<LibraryLink> links_;  // the document's, as the window last read them
    QComboBox* goesOn_ = nullptr;
    QFrame* goesOnRow_ = nullptr;
    QLabel* where_ = nullptr;  // in Goes on's place when there is nothing to choose
    QSlider* size_ = nullptr;
    QPushButton* saveGroom_ = nullptr;
    QPushButton* saveScalp_ = nullptr;
    QPushButton* add_ = nullptr;
    QLabel* status_ = nullptr;
};

}  // namespace groomlab::app
