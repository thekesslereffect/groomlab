// SPDX-License-Identifier: Apache-2.0
#pragma once

// The app's window shell, Maya's way: a QMainWindow with a menu bar (MainWindow::buildMenuBar) and
// no tool bar (the file's name is the window's title; the modes Groom / Look / Cards / Export are
// View > Mode and Ctrl+1..4; Render and the Graph Editor are in the GroomLab menu; Undo and Redo
// sit at the viewport's top-right), the viewport in the middle (OverlayHost: the viewport and what
// stays on the picture) and docks around it, movable and floatable, their layout saved between
// runs (MainWindow::saveLayout):
//
//   Groom Tools    left: Maya's Groom Tools (groom_tools.h, from palette.json): the group and
//                  symmetry, the tabs Tools / Paint / Correctives / Photos, the active tool's card,
//                  the sections (While sculpting, Guide groups & edits, Output)
//   Properties     right: what the mode is about (Groom: the Display options; Look: the look
//                  card; Cards: the cards panel; Export: the export panel)
//   Node List, Look Settings, Help   tabbed with Properties, shown on demand
//   Graph Editor   bottom: a bar (Add Node, Presets, the status line, the Edit menu), the node
//                  graph on an opaque canvas, the selected node's settings at its right (as Maya's)
//   Timeline       a strip under it while the groom animates
//
// The modes are workspaces: Groom shows the Groom Tools, the others hide them and give the
// Properties dock their own panel. The pieces keep the names the window's code and the tests
// use (lookCard, cardsPanel...); a panel (Panel) is a section of a dock now, shown by raising it
// (Guides, Maps, Correctives and Brush: the Groom Tools' tab or section).

#include <array>
#include <functional>
#include <string>
#include <vector>

#include <QObject>
#include <QPoint>
#include <QString>

#include "overlay.h"

class QAction;
class QDockWidget;
class QLabel;
class QLineEdit;
class QMainWindow;
class QSplitter;
class QStackedWidget;
class QTabBar;
class QTabWidget;
class QToolButton;
class QWidget;

namespace groomlab::app {

class IconRail;

class CardsPanel;
class ExportPanel;
class GroomTools;
class NodeGraphView;
class Timeline;

class AppShell : public QObject {
    Q_OBJECT
signals:
    // A Properties tab picked by hand (Cards and Export are their modes; the others Groom's).
    void propertiesTabPicked(int tab);

public:
    using Mode = OverlayHost::Mode;
    // The sections the window fills (setPanelContent) and shows by name (MainWindow::showUiPanel).
    enum class Panel { Guides, Nodes, Maps, Correctives, Look, Display, Brush, Node, Help, Count };

    AppShell(QMainWindow* window, OverlayHost* overlay);

    // ---- The pieces ---------------------------------------------------------------------------
    GroomTools* groomTools() const { return groomToolsWidget_; }
    // The side docks folded: `left` the Groom Tools (away altogether: they have no rail), else the
    // Properties (to its rail; the open page's icon). Kept across starts (MainWindow::saveLayout): the fold and the width it opens at.
    bool folded(bool left) const;
    int openWidth(bool left) const;
    void restoreFold(bool left, bool fold, int width);
    void unfold(bool left) { foldDock(left, false); }
    void toggleFold(bool left);                                // View > Panels > Fold (Ctrl+[ and Ctrl+])
    void setFoldKeys(const QString& left, const QString& right);  // their keys in the rails' tooltips
    void showToolsPage(int index);                             // a Groom Tools page (Shift+1..4), the dock open
    // The Properties pages' shortcuts in their tooltips: `keyOf` gives an action's (properties/pages' action).
    void setPageKeys(const std::function<QString(const std::string& action)>& keyOf);
    IconRail* rightRail() const { return rightRail_; }
    LookCard* lookCard() const { return lookCard_; }
    CardsPanel* cardsPanel() const { return cardsPanel_; }
    ExportPanel* exportPanel() const { return exportPanel_; }
    Timeline* timeline() const { return timeline_; }
    NodeGraphView* graph() const { return graph_; }
    // The Graph Editor's bar: Add Node, Presets and Edit (the window fills their menus), the status.
    QWidget* graphBar() const { return graphBar_; }
    QToolButton* graphAddButton() const { return graphAdd_; }
    QToolButton* graphPresetsButton() const { return graphPresets_; }
    QToolButton* graphEditButton() const { return graphEdit_; }
    QToolButton* graphSnapButton() const { return graphSnap_; }  // (hidden: the Edit menu's Snap to Grid)
    QLineEdit* graphFindBox() const { return graphFind_; }       // Find node: Enter picks and frames the first match
    // The wire style (its menu, the icon showing the style) and the Align buttons (left, centers,
    // right, spacing down; top, middles, bottom, spacing across), each named "graphAlign_<mode>":
    // made, hidden (the Edit menu's Align and Wire Style do it on the bar).
    QToolButton* graphWireButton() const { return graphWire_; }
    const std::vector<QToolButton*>& graphAlignButtons() const { return graphAlign_; }
    // The row of node buttons after Presets (node_catalog.h quickNodeTypes), each named
    // "graphQuick_<Type>", its type in the "nodeType" property: the window adds that node on a click.
    const std::vector<QToolButton*>& graphQuickButtons() const { return graphQuick_; }
    QLabel* graphStatus() const { return graphStatus_; }
    void setGraphStatus(const QString& text);  // what the last graph edit did

    // ---- The docks ----------------------------------------------------------------------------
    QDockWidget* groomToolsDock() const { return groomTools_; }
    QDockWidget* propertiesDock() const { return properties_; }
    QDockWidget* graphDock() const { return graphDock_; }
    QDockWidget* nodesDock() const { return nodesDock_; }
    QDockWidget* lookDock() const { return lookDock_; }
    QDockWidget* helpDock() const { return helpDock_; }
    // Every dock (View > Panels lists their toggles in this order).
    std::array<QDockWidget*, 6> docks() const;
    // The docks' sizes for a window of this size (a first run, or View > Reset Layout).
    void resetLayout();
    // A saved layout was put back (QMainWindow::restoreState): its docks kept as they were, the
    // mode's and the timeline's own visibility applied again over it.
    void layoutRestored();

    // ---- The Properties tabs (Groom and Look): Attributes (the groom's settings in the
    // Attribute Editor's order), then the look card's Material, Lighting and Render.
    enum class PropertiesTab { Attributes, Material, Lighting, Render, Cards, Export };
    void setPropertiesTab(PropertiesTab tab);  // shows the dock too
    PropertiesTab propertiesTab() const;
    QTabBar* propertiesTabs() const { return propertiesTabs_; }

    // ---- Modes (workspaces) -------------------------------------------------------------------
    void setMode(Mode mode);  // the docks and the overlay follow; no signal
    Mode mode() const { return mode_; }

    // ---- The groom ----------------------------------------------------------------------------
    // The groom's file name ("" no groom: what needs one is disabled and dimmed, the modes'
    // panels give way to "No groom open"); the window's title shows it.
    void setFileName(const QString& name, bool dirty);
    bool groomOpen() const { return !name_.isEmpty(); }
    // The active tool: its tile lit and its card shown, its name over the viewport.
    void setTool(const std::string& brushMode, bool select);

    // ---- The graph ----------------------------------------------------------------------------
    void setGraphShown(bool shown, int nodeCount);  // the Graph Editor dock shown (raised, focused) or closed
    bool graphShown() const;
    void setNodeCount(int nodeCount);  // the Graph Editor's title: "N nodes"
    int nodeCount() const { return nodeCount_; }

    // ---- Panels -------------------------------------------------------------------------------
    // A panel's content, placed in its dock section (the title names the tab or the dock).
    void setPanelContent(Panel panel, const QString& title, const QColor& dot, QWidget* content);
    // Shown: its dock shown and raised, its tab current; hidden: its dock closed (a tab: back to
    // the tools; Brush: the full settings folded; Node: kept, it is part of the Graph Editor).
    void showPanel(Panel panel, bool show);
    void togglePanel(Panel panel);
    bool panelShown(Panel panel) const;
    // The section holding the panel's content (its dock's for Look, Nodes and Help).
    QWidget* panel(Panel panel) const { return sections_[static_cast<std::size_t>(panel)]; }
    // A section's title changed (the Help page's subject, the selected node's category color).
    void setPanelTitle(Panel panel, const QString& title, const QColor& dot);

    // ---- The timeline -------------------------------------------------------------------------
    void setTimelineShown(bool shown);  // the strip shows while the groom animates

    // ---- The tiles' names ---------------------------------------------------------------------
    // The tool tiles' names under their icons (View > Rail Labels; off: compact icon tiles).
    void setRailLabels(bool shown);
    bool railLabels() const;

private:
    QDockWidget* makeDock(const QString& title, const char* name, QWidget* body);
    void refreshPages();     // the Properties page for the mode (or "No groom open")
    void refreshEnabled();   // what needs a groom

    QMainWindow* window_;
    OverlayHost* overlay_;
    Mode mode_ = Mode::Groom;
    QString name_;
    bool timelineShown_ = false;
    bool groomToolsWanted_ = true;  // the Groom Tools' visibility to bring back in Groom mode
    int nodeCount_ = 0;
    // The Graph Editor's bar.
    QWidget* graphBar_ = nullptr;
    QToolButton* graphAdd_ = nullptr;
    QToolButton* graphPresets_ = nullptr;
    QToolButton* graphEdit_ = nullptr;
    QToolButton* graphSnap_ = nullptr;
    QLineEdit* graphFind_ = nullptr;
    QToolButton* graphWire_ = nullptr;
    std::vector<QToolButton*> graphAlign_;
    std::vector<QToolButton*> graphQuick_;
    QLabel* graphStatus_ = nullptr;
    QLabel* graphCount_ = nullptr;  // "17 nodes" in the bar (the docked dock shows no title)
    // The pieces.
    GroomTools* groomToolsWidget_ = nullptr;
    LookCard* lookCard_ = nullptr;
    CardsPanel* cardsPanel_ = nullptr;
    ExportPanel* exportPanel_ = nullptr;
    Timeline* timeline_ = nullptr;
    NodeGraphView* graph_ = nullptr;
    // The docks and their insides.
    QDockWidget* groomTools_ = nullptr;
    QDockWidget* properties_ = nullptr;
    QDockWidget* graphDock_ = nullptr;
    QDockWidget* nodesDock_ = nullptr;
    QDockWidget* lookDock_ = nullptr;
    QDockWidget* helpDock_ = nullptr;
    QStackedWidget* propertiesStack_ = nullptr;
    QTabBar* propertiesTabs_ = nullptr;
    QWidget* displayPage_ = nullptr;
    QWidget* emptyPage_ = nullptr;
    QSplitter* graphSplit_ = nullptr;
    // The side docks' icon rails (their pages; the open page's icon folds the dock to its rail).
    IconRail* rightRail_ = nullptr;
    QWidget* leftContent_ = nullptr;   // the Groom Tools
    QWidget* rightContent_ = nullptr;  // the Properties' title and pages
    QLabel* propertiesTitle_ = nullptr;
    int leftWidth_ = 0, rightWidth_ = 0;  // a folded dock's width to open it at again
    void foldDock(bool left, bool fold);
    void placeRail(bool left, Qt::DockWidgetArea area);  // the rail on the dock's outer edge
    std::vector<std::string> pageActions_;  // the Properties pages' actions (properties/pages)
    QWidget* nodeSide_ = nullptr;
    QLabel* nodeDot_ = nullptr;
    QLabel* nodeTitle_ = nullptr;
    std::array<QWidget*, static_cast<std::size_t>(Panel::Count)> sections_{};
};

}  // namespace groomlab::app
