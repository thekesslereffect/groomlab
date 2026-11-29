// SPDX-License-Identifier: Apache-2.0
#pragma once

// The Groom Tools dock, as the redesign lays it out (research/ui-redesign/QT.md, "Groom Tools
// layout"; Maya's palette.py and Blender's Groom Tools panel follow the same shared definitions,
// engine/ui/palette.json through definitions.h). One model on every tab: pick a tool; right under
// the grid, the list of things the tab works on with the picked one's own settings under it;
// then the tool's card.
//
//   header        pinned over the scroll area (issue 73): the groom picker, the eyes (its hair; its
//                 guides, a split button: the arrow opens how they draw), the Graph Editor, Find
//                 Command, ⋯ More (palette.header.more: New Groom on Mesh, Theme)
//   tabs          pinned under it: palette.tabs as labeled tabs (Tools · Paint · Photos, the app's
//                 Outliner)
//   one scroll area, the rest:
//     status      a line that takes no room while it has nothing to say
//     the grid    Tools: the tool tiles in their category's tray (no names: the tray's tooltip),
//                 5 to a row, one-tone icons (the chosen one's in the accent); Invert Frozen and
//                 Unfreeze All beside Freeze. Paint has no tile: the tab is painting
//     no groom    one card: what is needed (New Groom on Mesh: pick the mesh file), the samples
//                 and Import ▾ (palette.empty)
//     the card    the tool's card (brush_panel.h; the tubes' blocks, tube_panel.h, inside it); the
//                 Paint tab's is Paint's; none on Photos. With no tool: one muted line
//     the list    Tools: Guide groups (the guides panel; Isolate is the eye in its header), then
//                 Correctives (palette.sections: its own card); Paint: Maps; Photos: the photos
//
// Every list row is one line (card_parts.h's list rows). palette.output (Maya's and Blender's
// Output strip) is not the app's: Export ▾ and Render ▾ sit in the menu bar's corner
// (MainWindow), the rest in the GroomLab menu; the first-groom steps float over the viewport
// (overlay.h). How the strands draw while sculpting is folded under the Correctives.
//
// The window (MainWindow) owns what the tools run: the dock asks (toolChosen, the signals below),
// the window does it and tells the dock back (setTool, setGroups, refresh).

#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include <QPointer>
#include <QString>
#include <QStringList>
#include <QTabBar>
#include <QWidget>

#include "card_parts.h"
#include "definitions.h"

class QAbstractButton;
class QCheckBox;
class QComboBox;
class QFrame;
class QLabel;
class QMenu;
class QPushButton;
class QScrollArea;
class QToolButton;
class QVBoxLayout;

namespace groomlab::app {

class BrushPanel;
class BrushSession;
class CorrectivesPanel;
class GroomDocument;
class GuidesPanel;
class MapsPanel;
class PopupPanel;
class TubePanel;

// ---- ToolGrid --------------------------------------------------------------------------------------
// Tiles in rows: as many to a row as fit at the largest button's minimum, (width + spacing) /
// (tile + spacing), at most `maxColumns`; the row's width split evenly between them.
class ToolGrid : public QWidget {
    Q_OBJECT
public:
    explicit ToolGrid(QWidget* parent = nullptr);
    void setButtons(std::vector<QAbstractButton*> buttons, int maxColumns);
    // Show the buttons `keep` is true for, placed in order without gaps; hide the rest.
    void setShown(const std::function<bool(QAbstractButton*)>& keep);
    const std::vector<QAbstractButton*>& shown() const { return buttons_; }
    void setMaxColumns(int maxColumns);
    int columnsFor(int width) const;
    int spacing() const { return spacing_; }
    QSize tile() const;  // the widest and tallest button's minimum
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int width) const override;
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void resizeEvent(QResizeEvent* event) override;
    bool event(QEvent* event) override;

private:
    void place();
    std::vector<QAbstractButton*> all_;
    std::vector<QAbstractButton*> buttons_;  // the ones shown
    int maxColumns_ = 64;
    int spacing_ = 4;
};

// ---- GroomTools ------------------------------------------------------------------------------------
class GroomTools : public QWidget {
    Q_OBJECT
public:
    explicit GroomTools(QWidget* parent = nullptr);
    // The hosted panels (children: deleted after this is half gone) stop telling it first.
    ~GroomTools() override;

    // ---- What it works on ----------------------------------------------------------------------
    void setSession(BrushSession* session);
    // The window's bindings (app_actions.h): the More menu, the empty state's buttons and the Parts
    // block's buttons are filled from the definitions with them (ids without a binding hidden, as in
    // the menus).
    void setBindings(const ui::Bindings& bindings, const ui::FillOptions& options);
    // The open groom's name ("" none: the empty state alone shows).
    void setGroomName(const QString& name);
    QString groomName() const;
    bool groomOpen() const { return !name_.isEmpty(); }
    // The document's grooms (the header's picker: its menu), the open one's index.
    void setGrooms(const QStringList& names, int current);
    // The guide groups, in tree order (children after their parents), each with its depth.
    struct GroupRow {
        std::string name;
        int depth = 0;
    };
    void setGroups(const std::vector<GroupRow>& groups);
    void setParts(const std::vector<std::string>& names);
    // The flow arrows and sinks the groom keeps (the Flow block's count, beside Clear all).
    void setFlowCount(std::size_t arrows, std::size_t sinks);
    // A button with a definitions menu (`ref`, e.g. "menus/output.export") that runs the window's
    // bindings: the empty state's Import ▾, the menu bar corner's Export ▾ and Render ▾. Its menu's
    // actions take `prefix` before their names, so the window's actions (found by name: tests,
    // scripts) stay the menu bar's own.
    static QToolButton* menuButton(const std::string& ref, const QString& text, const QString& tip, const ui::Bindings& bindings,
                                   const ui::FillOptions& options, QWidget* parent, const QString& prefix = QStringLiteral("groomTools_"));

    // ---- The tool ------------------------------------------------------------------------------
    // The active tool: a catalog id ("" none, the camera), its tiles lit and its card shown.
    void setTool(const std::string& id);
    const std::string& tool() const { return tool_; }
    // The group brushes edit (the session's: its group, else the first group at its level; "" every
    // level), and the one Isolate shows at full color with its child groups ("": Isolate off).
    std::string currentGroup() const;
    std::string isolatedGroup() const;
    // Everything takes the session's settings again (a radius drag, a picked level, a script).
    void refresh();
    // The tool tiles' names under their icons (View > Rail Labels): off, compact icon tiles.
    void setTileLabels(bool shown);
    bool tileLabels() const { return tileLabels_; }
    void setHairVisible(bool visible);  // the hair's eye (no signal)
    bool hairVisible() const;
    void setGuidesVisible(bool visible);  // the guides' eye (no signal)
    bool guidesVisible() const;
    void setTubesVisible(bool visible);  // the tubes' eye (no signal)
    bool tubesVisible() const;
    // A line under the header (a tool that could not start, what to do first); "" hides it.
    void setStatus(const QString& text);
    QString status() const;

    // ---- Tabs and lists -----------------------------------------------------------------------
    // The tab by palette.json's id or an alias ("tools", "paint", "photos" or "reference";
    // "correctives", "sculpt" and "guides": the Tools tab, its guide groups and correctives). False
    // for another word.
    bool showTab(const QString& id);
    QString currentTab() const;
    // The lists the window fills: the Paint tab's maps panel (its Mode, Value + Fill and color go
    // into the Paint card), the Correctives tab's panel, the Tools tab's guides panel (Isolate in
    // its header), the Photos tab's panel. Their own scroll areas fit their content here: the
    // column scrolls as one.
    void setPaintContent(QWidget* content);
    void setCorrectivesContent(QWidget* content);
    void setGroupsContent(QWidget* content);
    void setPhotosContent(QWidget* content);
    void setOutlinerContent(QWidget* content);  // the app's Outliner tab (palette.json's, hosts ["app"])
    // The tubes' blocks read the groom again (the selection or the solo changed, an undo, a graph
    // edit): now while a tool that shows them is on, else when one is picked.
    void refreshTubes();

    // ---- The pieces (tests) ---------------------------------------------------------------------
    QAbstractButton* tile(const std::string& id) const;  // the tool's first tile (the Paint tab's for Paint)
    std::vector<QAbstractButton*> tiles() const;         // every tool tile, Invert Frozen and Unfreeze All among them
    std::vector<ToolGrid*> grids() const { return grids_; }
    BrushPanel* card() const { return card_; }
    TubePanel* tubePanel() const { return tubes_; }
    QLabel* noToolLabel() const { return noTool_; }
    QToolButton* isolateButton() const { return isolate_; }
    QAbstractButton* symmetryBox() const;  // the card's ⇆ Mirror chip
    QComboBox* symmetryMode() const;
    QToolButton* eyeButton() const { return eye_; }
    QToolButton* guidesEyeButton() const { return guidesEye_; }
    QToolButton* tubesEyeButton() const { return tubesEye_; }
    QToolButton* graphButton() const { return graph_; }
    QToolButton* findButton() const { return find_; }
    QToolButton* groomPicker() const { return groomPicker_; }
    // The guides' split button's arrow and its popup (the window fills it: Parts, Flow, Instances,
    // Smoothed, Width, Points, Colors).
    QToolButton* guidesDisplayButton() const { return guidesDisplay_; }
    PopupPanel* guideDisplayPopup() const { return guideDisplay_; }
    // The tubes' split button's arrow and its popup: how they draw (the Tube panel's display block).
    QToolButton* tubesDisplayButton() const { return tubesDisplay_; }
    PopupPanel* tubeDisplayPopup() const { return tubeDisplay_; }
    QVBoxLayout* guideDisplayRows() const { return guideRows_; }  // its top: the window's rows
    // What the card's header says the next stroke edits ("● primary on Base groom"; Paint: "on density").
    QString editingText(const std::string& tool) const;
    bool editingLayer() const;  // a corrective or a Sculpt node is picked: the tools that can't edit it greyed
    QWidget* emptyState() const { return empty_; }
    QWidget* header() const { return header_; }  // pinned: not in the scroll area
    // The header's Agent badge (an AI agent connected through the agent link) and its Stop.
    void setAgentConnected(bool connected);
    QWidget* agentBadge() const { return agentBadge_; }
    QWidget* topPart() const { return top_; }
    QWidget* work() const { return work_; }
    QTabBar* tabBar() const { return tabs_; }
    void setTabsShown(bool shown) {  // false: a rail alone picks the page
        tabsShown_ = shown;
        refreshVisibility();
    }
    QScrollArea* scrollArea() const { return scroll_; }

signals:
    void rootModeChanged();  // the Tube card's root mode started, left or changed (tube_panel.h)
    // A tile: the catalog id ("select", "freeze", "paint", "comb"...).
    void toolChosen(const QString& id);
    void unfreezeAllRequested();  // the Unfreeze All tile
    void invertFrozenRequested();  // the Invert Frozen tile
    void settingsChanged();       // the card or a picked group edited the brush settings
    void guidesEdited();          // the card or the tubes changed the guides (a tube edit, Apply)
    void tubesPreviewed();        // the tube outline editor's live preview (no undo step): evaluate and redraw
    void lengthsPreviewed();      // the Keys block changed the Length Keys preview: evaluate and redraw
    void clearFlowRequested();
    void isolateChanged();        // Isolate or the group: the display's isolated level
    void hairVisibilityToggled(bool visible);    // the hair's eye: the strands alone
    void guidesVisibilityToggled(bool visible);  // the guides' eye: every guide group (Properties > Guides)
    void tubesVisibilityToggled(bool visible);   // the tubes' eye: with every tool (the display's Tubes)
    void graphRequested();
    void findRequested();          // the header's search: Find Command
    void agentStopRequested();     // the Agent badge's Stop
    void groomPicked(int index);   // the picker's menu: another groom of the document
    void tabChanged(const QString& id);
    void toolStopRequested();  // a corrective picked greys the tool's tile: no tool (the camera)
    // A tube hierarchy level's tubes kept in view, or let go (""): the guides display's Level, a
    // Guide groups row's tube, the Roots card's Lock view (TubePanel::setTubeView).
    void tubeViewChanged(const QString& group);

private:
    QToolButton* makeTile(const std::string& id, const QString& label, const QString& tip);
    void refreshTiles();       // checked state and the icons' tint
    void refreshCard();        // the card for the tool and the tab
    void keepScroll(const std::string& card);  // another card: the panel held where it is scrolled
    void refreshVisibility();  // empty state vs the work, the tab's grid, card and list
    void groupPicked(const std::string& name);  // a guide groups row clicked
    QToolButton* menuChip(const ui::Item& item, const ui::Bindings& bindings, const ui::FillOptions& options, QWidget* parent);
    void fitScroll(QWidget* content);  // a hosted panel's own scroll area as tall as its content

    BrushSession* session_ = nullptr;
    bool updating_ = false;
    // The group whose level view was last applied (refresh: a level of a tube hierarchy picked).
    const GroomDocument* levelViewDocument_ = nullptr;
    std::string levelViewGroup_;
    QString name_;
    std::string tool_;
    bool tileLabels_ = true;  // the names under the icons (View > Tool Labels off: icons alone)
    std::vector<GroupRow> groups_;
    // The header (pinned over the scroll area), then the top: the status, the tabs, the grid.
    QWidget* header_ = nullptr;
    QWidget* top_ = nullptr;
    QToolButton* groomPicker_ = nullptr;
    QMenu* groomMenu_ = nullptr;
    QStringList grooms_;
    int groomIndex_ = -1;
    QToolButton* guidesDisplay_ = nullptr;
    PopupPanel* guideDisplay_ = nullptr;
    QToolButton* tubesEye_ = nullptr;
    QToolButton* tubesDisplay_ = nullptr;
    PopupPanel* tubeDisplay_ = nullptr;
    QVBoxLayout* guideRows_ = nullptr;
    QToolButton* find_ = nullptr;
    QWidget* pages_ = nullptr;  // the tabs' row, pinned under the header
    QToolButton* eye_ = nullptr;
    QToolButton* guidesEye_ = nullptr;
    QToolButton* graph_ = nullptr;
    QToolButton* more_ = nullptr;
    QWidget* agentBadge_ = nullptr;
    QMenu* moreMenu_ = nullptr;
    QLabel* status_ = nullptr;
    QTabBar* tabs_ = nullptr;
    bool tabsShown_ = true;
    std::vector<std::string> tabIds_;
    QWidget* toolsGrid_ = nullptr;  // the categories' grids (Tools, Correctives)
    QWidget* paintGrid_ = nullptr;  // the Paint tile (Paint)
    std::map<std::string, std::vector<QToolButton*>> tiles_;
    std::vector<QToolButton*> allTiles_;
    std::vector<ToolGrid*> grids_;
    std::vector<QWidget*> gridLabels_;  // each grid's category name (hidden with an empty grid)
    // Scrolls.
    QScrollArea* scroll_ = nullptr;
    // The card (tab/tool) shown; a tool picked leaves the panel where it is scrolled (issue 114),
    // held there (scrollHeld_) while scrollPending_() as the new card lays out.
    std::string scrollCard_;
    bool scrollCardSet_ = false;
    int scrollHeld_ = 0;
    std::function<bool()> scrollPending_;
    QFrame* empty_ = nullptr;
    QVBoxLayout* emptyItems_ = nullptr;
    QWidget* work_ = nullptr;
    BrushPanel* card_ = nullptr;
    QLabel* noTool_ = nullptr;
    TubePanel* tubes_ = nullptr;
    bool tubesStale_ = false;
    std::map<std::string, QWidget*> lists_;  // by tab id: the holder of its list (and by section id: Correctives)
    std::map<std::string, std::string> sectionTabs_;  // a section's card: the tab it shows on
    QPointer<MapsPanel> maps_;
    QPointer<CorrectivesPanel> correctives_;
    QPointer<GuidesPanel> guides_;
    QToolButton* isolate_ = nullptr;
    // The buttons that run a binding, with the binding's enabled state (refresh).
    std::vector<std::pair<QPointer<QAbstractButton>, std::function<bool()>>> enables_;
};

}  // namespace groomlab::app
